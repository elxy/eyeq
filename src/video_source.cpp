#include "video_source.hpp"

#include <cmath>
#include <limits>
#include <set>
#include <stdexcept>

#include <spdlog/spdlog.h>
#include <spdlog/fmt/fmt.h>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
#include <libavutil/display.h>
#include <libavutil/frame.h>
#include <libavutil/opt.h>
}

#include "log.hpp"
#include "utils.hpp"

using namespace EYEQ;

namespace {

// Filter that turns a frame with the given display matrix upright, or "" when
// none is needed. This mirrors the ffmpeg CLI autorotate (get_rotation() in
// fftools/cmdutils.c and the insertion in fftools/ffmpeg_filter.c), so eyeq
// shows a tagged file in the same orientation as `ffmpeg` transcodes it.
std::string AutorotateFilter(const int32_t *matrix) {
  double theta = -std::round(av_display_rotation_get(matrix));
  theta -= 360 * std::floor(theta / 360 + 0.9 / 360);
  if (std::fabs(theta - 90) < 1.0) {
    return matrix[3] > 0 ? "transpose=cclock_flip" : "transpose=clock";
  }
  if (std::fabs(theta - 180) < 1.0) {
    std::string filter = matrix[0] < 0 ? "hflip" : "";
    if (matrix[4] < 0) {
      filter += filter.empty() ? "vflip" : ",vflip";
    }
    return filter;
  }
  if (std::fabs(theta - 270) < 1.0) {
    return matrix[3] < 0 ? "transpose=clock_flip" : "transpose=cclock";
  }
  if (std::fabs(theta) > 1.0) {
    return fmt::format("rotate={:f}*PI/180", theta);
  }
  return matrix[4] < 0 ? "vflip" : "";
}

// "fmt(range, colorspace/primaries/transfer), WxH". Hardware frames are shown
// as "hwfmt[swfmt]" when with_hw is set, as their software format otherwise,
// so that frames differing only in where they live compare equal.
std::string FrameString(const AVFrame *frame, bool with_hw) {
  // av_*_name() returns nullptr for values outside the known tables
  auto name = [](const char *s) { return s ? s : "invalid"; };
  std::string format = name(av_get_pix_fmt_name(static_cast<AVPixelFormat>(frame->format)));
  if (frame->hw_frames_ctx) {
    const auto *hw_frames = reinterpret_cast<const AVHWFramesContext *>(frame->hw_frames_ctx->data);
    const char *sw = name(av_get_pix_fmt_name(hw_frames->sw_format));
    format = with_hw ? fmt::format("{}[{}]", format, sw) : sw;
  }
  return fmt::format("{}({}, {}/{}/{}), {}x{}", format, name(av_color_range_name(frame->color_range)),
                     name(av_color_space_name(frame->colorspace)),
                     name(av_color_primaries_name(frame->color_primaries)),
                     name(av_color_transfer_name(frame->color_trc)), frame->width, frame->height);
}

// Matrix libplacebo would guess for a YCbCr frame whose colorspace tag it does
// not implement, or AVCOL_SPC_UNSPECIFIED when the tag is usable as is (or the
// frame is not ordinary YCbCr). Mirrors pl_frame_from_avframe(): tags that
// pl_system_from_av() maps to UNKNOWN (or RGB on a YCbCr format) fall back to
// pl_color_system_guess_ycbcr(), i.e. BT.709 for HD and BT.601 for SD.
AVColorSpace GuessedMatrix(const AVFrame *frame) {
  AVPixelFormat format = static_cast<AVPixelFormat>(frame->format);
  if (frame->hw_frames_ctx) {
    format = reinterpret_cast<const AVHWFramesContext *>(frame->hw_frames_ctx->data)->sw_format;
  }
  const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(format);
  // Same notion of "regular YUV" as libavfilter's ff_fmt_is_regular_yuv(); gray
  // has no chroma, so the matrix does not matter for it
  if (!desc || desc->nb_components < 3 ||
      (desc->flags & (AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_PAL | AV_PIX_FMT_FLAG_XYZ | AV_PIX_FMT_FLAG_FLOAT |
                      AV_PIX_FMT_FLAG_BAYER))) {
    return AVCOL_SPC_UNSPECIFIED;
  }
  switch (frame->colorspace) {
  case AVCOL_SPC_BT709:
  case AVCOL_SPC_BT470BG:
  case AVCOL_SPC_SMPTE170M:
  case AVCOL_SPC_SMPTE240M:
  case AVCOL_SPC_YCGCO:
  case AVCOL_SPC_YCGCO_RE:
  case AVCOL_SPC_YCGCO_RO:
  case AVCOL_SPC_BT2020_NCL:
  case AVCOL_SPC_BT2020_CL:
  case AVCOL_SPC_ICTCP:
    return AVCOL_SPC_UNSPECIFIED; // implemented by libplacebo
  default:
    break;
  }
  return (frame->width >= 1280 || frame->height > 576) ? AVCOL_SPC_BT709 : AVCOL_SPC_SMPTE170M;
}

// Glob metacharacters recognized by FFmpeg's image2 demuxer (see is_glob() in img2dec.c)
constexpr std::string_view kGlobMetaChars = "*?[]{}";

/**
 * @brief Query whether the image2 demuxer exposes the given pattern_type named constant
 *
 * The available set differs across FFmpeg builds, so it must be probed instead of assumed:
 *   - "glob_sequence" was removed in FFmpeg 8.x (libavformat 62)
 *   - neither "glob" nor "glob_sequence" exists when FFmpeg is built without HAVE_GLOB
 * Passing an unsupported value to avformat_open_input() is fatal, hence the up-front probe.
 */
bool image2_has_pattern_type(const char *name) {
  static std::mutex mutex;
  static std::map<std::string, bool> cache;
  std::lock_guard<std::mutex> lock(mutex);
  if (auto it = cache.find(name); it != cache.end())
    return it->second;

  bool available = false;
  const AVInputFormat *ifmt = av_find_input_format("image2");
  const AVClass *cls = ifmt ? ifmt->priv_class : nullptr;
  if (cls) {
    const AVOption *opt =
        av_opt_find2(static_cast<void *>(&cls), "pattern_type", nullptr, 0, AV_OPT_SEARCH_FAKE_OBJ, nullptr);
    if (opt && opt->unit)
      available = av_opt_find(static_cast<void *>(&cls), name, opt->unit, 0, AV_OPT_SEARCH_FAKE_OBJ) != nullptr;
  }
  cache.emplace(name, available);
  return available;
}

/**
 * @brief Detect glob metacharacters in a path, with or without the legacy '%' escape
 *
 * @param legacy_escaped Set to true if any metacharacter is '%'-escaped, i.e. the old
 *                       glob_sequence syntax such as "dir/%*.dpx"
 */
bool has_glob_meta(const std::string &path, bool &legacy_escaped) {
  legacy_escaped = false;
  bool found = false;
  for (size_t i = 0; i < path.size(); i++) {
    if (kGlobMetaChars.find(path[i]) == std::string_view::npos)
      continue;
    found = true;
    if (i > 0 && '%' == path[i - 1])
      legacy_escaped = true;
  }
  return found;
}

/**
 * @brief Drop legacy glob_sequence escapes, e.g. "dir%*.dpx" becomes "dir*.dpx"
 */
std::string drop_glob_escapes(const std::string &path) {
  std::string out;
  out.reserve(path.size());
  for (size_t i = 0; i < path.size(); i++) {
    if ('%' == path[i] && i + 1 < path.size() && kGlobMetaChars.find(path[i + 1]) != std::string_view::npos)
      continue;
    out += path[i];
  }
  return out;
}

/**
 * @brief Add legacy glob_sequence escapes, e.g. "dir*.dpx" becomes "dir%*.dpx"
 */
std::string add_glob_escapes(const std::string &path) {
  std::string out;
  out.reserve(path.size() * 2);
  for (char c : path) {
    if (kGlobMetaChars.find(c) != std::string_view::npos)
      out += '%';
    out += c;
  }
  return out;
}

} // namespace

VideoSource::VideoSource(std::string filename, std::string filter_graph, int decode_threads, HardwareDecoder hw_decoder,
                         bool autorotate)
    : filename_(std::move(filename)), hw_decoder_(hw_decoder), filter_graph_(std::move(filter_graph)),
      autorotate_(autorotate), max_cached_frames_(kMaxCachedFrames), decode_threads_(decode_threads) {
  fmt_ctx_ = nullptr;
  dec_ctx_ = nullptr;
  stream_index_ = -1;
  stream_ = nullptr;

  graph_ = nullptr;

  OpenStream();

  // FIXME: avg_frame_rate may be inaccurate for some video files
  frame_rate_ = av_q2d(stream_->avg_frame_rate);
  time_base_ = av_q2d(stream_->time_base);
  start_pts_ = ((float)fmt_ctx_->start_time / AV_TIME_BASE) / time_base_;
  end_pts_ = ((float)fmt_ctx_->duration / AV_TIME_BASE) / time_base_ + start_pts_;

  current_frame_index_ = -1;
  current_frame_pts_ = start_pts_;

  have_seeked_ = false;
  current_frame_serial_ = -1;
}
VideoSource::~VideoSource() {
  Stop();

  avfilter_graph_free(&graph_);
  avcodec_free_context(&dec_ctx_);
  avformat_close_input(&fmt_ctx_);
  av_buffer_unref(&hw_device_ctx_);
}

AVFrame *VideoSource::CurrentFrameLocked() const {
  if (current_frame_index_ >= 0 && current_frame_index_ < (int)frame_buffer_.size()) {
    return frame_buffer_[current_frame_index_].get();
  }
  if (current_frame_index_ < 0 && !frame_buffer_.empty()) {
    return frame_buffer_[0].get();
  }
  return nullptr;
}

AVFrame *VideoSource::RequireCurrentFrameLocked(const char *caller) const {
  AVFrame *frame = CurrentFrameLocked();
  if (!frame) {
    throw std::logic_error(fmt::format("{}: {}() called before any frame is decoded", filename_, caller));
  }
  return frame;
}

int VideoSource::Width() {
  std::unique_lock<std::mutex> lock(buffer_mutex_);

  AVFrame *frame = CurrentFrameLocked();
  Logger->trace("Use frame {} to guess width...", fmt::ptr(frame));

  if (frame) {
    Logger->trace("frame resolution {}x{}", frame->width, frame->height);
    return frame->width;
  } else {
    return dec_ctx_->width;
  }
}

int VideoSource::Height() {
  std::unique_lock<std::mutex> lock(buffer_mutex_);

  AVFrame *frame = CurrentFrameLocked();

  if (frame) {
    return frame->height;
  } else {
    return dec_ctx_->height;
  }
}

void VideoSource::ResolveMatrix(AVFrame *frame) {
  // The YCbCr matrix is decided once, here, before the filter graph: swscale
  // (any format conversion in the filter graph, including the rgb48le
  // fallback) assumes BT.601 for an unspecified matrix whatever the size,
  // while libplacebo guesses by size. Writing libplacebo's guess to the frame
  // makes both paths decode with the same matrix.
  const AVColorSpace guess = GuessedMatrix(frame);
  if (guess == AVCOL_SPC_UNSPECIFIED) {
    return;
  }
  if (!matrix_guessed_from_.has_value()) {
    const char *tag = av_color_space_name(frame->colorspace);
    Logger->debug(
        "{}: YCbCr matrix tag '{}' is {}; assuming {} from the {}x{} frame size (libplacebo's rule), for both "
        "the filters and the rendering",
        filename_, tag ? tag : "invalid",
        frame->colorspace == AVCOL_SPC_UNSPECIFIED ? "missing" : "not supported by libplacebo",
        av_color_space_name(guess), frame->width, frame->height);
    std::lock_guard<std::mutex> lock(buffer_mutex_);
    matrix_guessed_from_ = frame->colorspace;
  }
  frame->colorspace = guess;
}

std::optional<AVColorSpace> VideoSource::MatrixGuessedFrom() {
  std::unique_lock<std::mutex> lock(buffer_mutex_);
  return matrix_guessed_from_;
}

std::shared_ptr<AVFrame> VideoSource::CurrentFrame() {
  std::unique_lock<std::mutex> lock(buffer_mutex_);
  RequireCurrentFrameLocked("CurrentFrame");
  if (current_frame_index_ >= 0) {
    return frame_buffer_[current_frame_index_];
  }
  return frame_buffer_[0];
}

std::string VideoSource::EffectiveFilter() {
  std::unique_lock<std::mutex> lock(buffer_mutex_);
  return effective_filter_;
}

bool VideoSource::IsHdr() {
  std::unique_lock<std::mutex> lock(buffer_mutex_);
  const AVFrame *frame = RequireCurrentFrameLocked("IsHdr");
  // A mapped Dolby Vision RPU is rendered as BT.2020 + PQ whatever the tags say; profile 5 streams usually carry
  // no transfer/primaries tags at all, so the tags alone would call them SDR.
  return frame->color_trc == AVCOL_TRC_SMPTE2084 || frame->color_trc == AVCOL_TRC_ARIB_STD_B67 ||
         MapsDolbyVisionRpu(frame);
}

std::string VideoSource::OutputFrameString() {
  std::unique_lock<std::mutex> lock(buffer_mutex_);
  return FrameString(RequireCurrentFrameLocked("OutputFrameString"), true);
}

std::optional<std::string> VideoSource::FilterChangeString() {
  std::unique_lock<std::mutex> lock(buffer_mutex_);
  const AVFrame *frame = RequireCurrentFrameLocked("FilterChangeString");
  if (FrameString(frame, false) == decoded_frame_key_) {
    return std::nullopt;
  }
  return decoded_frame_string_;
}

void VideoSource::SetMaxCachedFrames(size_t max_cached_frames) {
  if (one_thread_.joinable()) {
    Logger->critical("SetMaxCachedFrames() called after Start(), this is a bug");
    std::abort();
  }
  max_cached_frames_ = max_cached_frames;
  SPDLOG_LOGGER_TRACE(Logger, "{}: frame cache set to {}", filename_, max_cached_frames_);
}

int VideoSource::GetCurrentFrameSerial() {
  if (!have_seeked_.load()) {
    return current_frame_serial_.load();
  }

  std::unique_lock<std::mutex> lock(buffer_mutex_);
  if (current_frame_index_ < 0 || current_frame_index_ >= (int)frame_buffer_.size()) {
    return -1;
  }
  int64_t pts = frame_buffer_[current_frame_index_]->pts;

  if (!pts_to_serial_.empty()) {
    auto it = pts_to_serial_.find(pts);
    if (it != pts_to_serial_.end()) {
      return it->second;
    }
  }

  // Fallback: estimate using pts/duration (CFR scenario)
  int64_t duration = frame_buffer_[current_frame_index_]->duration;
  if (AV_NOPTS_VALUE != pts && duration > 0) {
    return static_cast<int>(pts / duration);
  }
  return -1;
}

void VideoSource::SaveCurrentFrame(const std::filesystem::path &path) {
  std::unique_lock<std::mutex> lock(buffer_mutex_);
  buffer_cv_.wait(lock, [this]() {
    return (int)frame_buffer_.size() > current_frame_index_ || eof_.load() || stop_requested_.load() ||
           decode_failed_.load();
  });
  if (stop_requested_.load() || decode_failed_.load()) {
    lock.unlock();
    ThrowIfUnavailable();
  }
  if ((int)frame_buffer_.size() <= current_frame_index_) {
    Logger->error("Current frame index {} out of range, please check bugs!", current_frame_index_);
    return;
  }

  AVFrame *frame = frame_buffer_[current_frame_index_].get();

  std::string format;
  auto ext = path.extension();
  if (!ext.empty()) {
    format = ext.u8string();
    if (!format.empty() && format[0] == '.') {
      format.erase(0, 1);
    }
  }

  save_frame(frame, path, format);
}

void VideoSource::Start(size_t start_frame) {
  if (one_thread_.joinable()) {
    return;
  }

  // Clear the cancellation/failure state and arm the decode loop before the
  // thread exists, so a Stop() immediately after Start() cannot race the
  // thread's own "decoding_active_ = true" and leave it spinning forever.
  stop_requested_ = false;
  decode_failed_ = false;
  {
    std::lock_guard<std::mutex> lock(buffer_mutex_);
    decode_error_ = nullptr;
  }
  decoding_active_ = true;

  // Fast path: when seeking a large number of frames, build keyframe index and
  // seek directly to the nearest keyframe before the target, then only decode
  // the remaining frames within the GOP.  This avoids decoding thousands of
  // frames sequentially.
  static constexpr size_t kSeekFrameThreshold = 500;
  if (start_frame >= kSeekFrameThreshold) {
    BuildKeyFrameIndex();

    int target_serial = static_cast<int>(start_frame);
    if (target_serial >= total_frames_) {
      target_serial = total_frames_ - 1;
    }

    // Find the nearest keyframe before the target
    auto it = keyframe_serial_index_.upper_bound(target_serial);
    int keyframe_serial;
    int64_t keyframe_pts;
    if (it == keyframe_serial_index_.begin()) {
      keyframe_serial = it->first;
      keyframe_pts = it->second;
    } else {
      --it;
      keyframe_serial = it->first;
      keyframe_pts = it->second;
    }

    int frames_to_skip = target_serial - keyframe_serial;

    Logger->debug("Fast seek: target_serial={}, keyframe_serial={}, frames_to_skip={} (saved {} full decodes)",
                  target_serial, keyframe_serial, frames_to_skip, target_serial - frames_to_skip);

    // The request is pending before the thread starts; the decode loop picks it
    // up on its first iteration (no waiter because this is the initial seek).
    {
      std::lock_guard<std::mutex> lock(seek_mutex_);
      seek_request_ =
          SeekRequest{++seek_seq_, keyframe_pts, static_cast<size_t>(frames_to_skip), true, false, false, false, ""};
    }
    have_seeked_ = true;
  } else {
    start_frame_serial_ = start_frame;
    current_frame_serial_ = static_cast<int>(start_frame) - 1;
  }

  one_thread_ = std::thread(&VideoSource::AllInOneThread, this);
}

void VideoSource::Stop() {
  // Change the cancellation flag under the mutexes that guard the wait
  // predicates, so a consumer cannot miss the wakeup between evaluating the
  // predicate and enqueueing on the condition variable. Then wake all waiters
  // and cancel any seek request that is still in flight.
  {
    std::lock_guard<std::mutex> buffer_lock(buffer_mutex_);
    std::lock_guard<std::mutex> seek_lock(seek_mutex_);
    stop_requested_ = true;
    decoding_active_ = false;
    if (seek_request_.pending) {
      seek_request_.pending = false;
      seek_request_.completed = true;
      seek_request_.cancelled = true;
    }
  }
  buffer_cv_.notify_all();
  seek_cv_.notify_all();

  if (one_thread_.joinable()) {
    one_thread_.join();
  }
}

void VideoSource::Restart() {
  // Make sure the old decode thread is gone before touching its state.
  Stop();

  {
    std::lock_guard<std::mutex> lock(buffer_mutex_);
    frame_buffer_.clear();
    current_frame_index_ = -1;
    current_frame_pts_ = start_pts_;
    eof_ = false;
    have_seeked_ = false;
    current_frame_serial_ = -1;
    decode_error_ = nullptr;
  }
  {
    std::lock_guard<std::mutex> lock(seek_mutex_);
    seek_request_ = SeekRequest{};
  }
  start_frame_serial_ = 0;
  avfilter_graph_free(&graph_);
  avcodec_flush_buffers(dec_ctx_);

  // The demuxer stayed open across Stop(); rewind it so the new decode thread
  // reads from the first frame again.
  const int ret = av_seek_frame(fmt_ctx_, stream_index_, start_pts_, AVSEEK_FLAG_BACKWARD);
  if (ret < 0) {
    throw std::runtime_error(
        fmt::format("could not rewind {} for restart, {}: {}", filename_, ret, ffmpeg_error_string(ret)));
  }
  Start(0);
}

std::shared_ptr<AVFrame> VideoSource::GetNextFrame(int timeout_ms) {
  // Buffer must have enough frames, unless EOF has been reached or the source
  // has been stopped / failed.
  std::unique_lock<std::mutex> lock(buffer_mutex_);

  std::chrono::milliseconds timeout = get_timeout(timeout_ms);
  buffer_cv_.wait_for(lock, timeout, [this]() {
    return (int)frame_buffer_.size() > current_frame_index_ + 1 || eof_.load() || stop_requested_.load() ||
           decode_failed_.load();
  });

  if (stop_requested_.load() || decode_failed_.load()) {
    lock.unlock();
    ThrowIfUnavailable();
  }

  if ((int)frame_buffer_.size() <= current_frame_index_ + 1) {
    SPDLOG_LOGGER_TRACE(Logger, "frame_buffer_.size() {}, current_frame_index_ {}, eof_ {}", frame_buffer_.size(),
                        current_frame_index_, eof_.load());
    if (eof_) {
      throw std::out_of_range("VideoSource meet EOF, cannot get next frame");
    } else {
      throw timeout_error("VideoSource cannot get next frame, please wait for a moment");
    }
  }

  // Move to next frame and return
  current_frame_index_++;

  // Get current frame
  auto frame = frame_buffer_[current_frame_index_];
  current_frame_pts_ = frame->pts;
  if (!have_seeked_.load()) {
    current_frame_serial_ += 1;
  }

  CleanupOldFrames();

  SPDLOG_LOGGER_TRACE(Logger, "GetNextFrame frame {}, pts {}. frame_buffer_.size() {}, current_frame_index_ {}",
                      fmt::ptr(frame.get()), frame->pts, frame_buffer_.size(), current_frame_index_);
  return frame;
}

std::shared_ptr<AVFrame> VideoSource::GetPrevFrame(int timeout_ms) {
  // The cache-hit fast path below is still a consumer operation; it must not
  // hand out frames after Stop()/a decode failure.
  if (stop_requested_.load() || decode_failed_.load()) {
    ThrowIfUnavailable();
  }

  std::shared_ptr<AVFrame> frame;
  int64_t current_pts = 0;
  {
    std::unique_lock<std::mutex> lock(buffer_mutex_);
    if (current_frame_index_ < 0) {
      throw timeout_error("Get previous frame before any frame decoded, please wait for a moment");
    } else if (current_frame_index_ > 0) {
      // Normal case: move back one frame
      current_frame_index_--;
      frame = frame_buffer_[current_frame_index_];
      current_frame_pts_ = frame->pts;
      if (!have_seeked_.load()) {
        current_frame_serial_ -= 1;
      }
      SPDLOG_LOGGER_TRACE(Logger, "GetPrevFrame frame {}, pts {}. frame_buffer_.size() {}, current_frame_index_ {}",
                          fmt::ptr(frame.get()), frame->pts, frame_buffer_.size(), current_frame_index_);
      return frame;
    }
    // Snapshot the cursor under the same lock that the decode thread uses before
    // touching frame_buffer_ / current_frame_pts_.
    current_pts = current_frame_pts_;
  }

  // If already at the first frame, cannot step back further; need to decode earlier frames
  // Check if we can re-decode earlier frames
  int64_t target_pts = current_pts - 1;
  int64_t keyframe_pts = FindNearestKeyframePts(target_pts);
  if (keyframe_pts < 0) {
    throw std::out_of_range(
        fmt::format("No keyframe earlier than (pts {}, {:.3f}s) found", current_pts, current_pts * time_base_));
  }
  SPDLOG_LOGGER_TRACE(Logger, "Get previous keyframe pts {} ({:.3f} s) for target pts {}", keyframe_pts,
                      keyframe_pts * time_base_, target_pts);

  // Calculate how many frames lie between the keyframe and the target
  size_t frames_to_skip = 0;
  {
    int64_t diff_pts = current_pts - keyframe_pts;
    int64_t interval_pts = static_cast<int64_t>(1. / (time_base_ * frame_rate_));
    size_t frames_in_gop = static_cast<size_t>(diff_pts / interval_pts);
    if (frames_in_gop > max_cached_frames_) {
      // GOP exceeds cache: skip early frames (decode-only, no filter/buffer) so that
      // only the frames around the target end up in the buffer.
      frames_to_skip = frames_in_gop - max_cached_frames_ / 2;
      SPDLOG_LOGGER_TRACE(Logger, "GOP size ({}) exceeds cache ({}), skipping {} frames via seek", frames_in_gop,
                          max_cached_frames_, frames_to_skip);
    }
  }

  // Request the decode thread to re-decode from the keyframe and wait for that
  // exact request to be acknowledged (cancellable by Stop / decode failure).
  IssueSeek(keyframe_pts, frames_to_skip, timeout_ms);

  // Wait for the decode thread to fill the buffer
  std::unique_lock<std::mutex> lock(buffer_mutex_);
  std::chrono::milliseconds timeout = get_timeout(timeout_ms);
  bool frame_found = buffer_cv_.wait_for(lock, timeout, [this, target_pts]() {
    if (stop_requested_.load() || decode_failed_.load()) {
      return true;
    }
    if (frame_buffer_.empty()) {
      return false;
    } else if (frame_buffer_.size() >= max_cached_frames_) {
      // If buffer is full, waiting further won't yield target_pts
      return true;
    }
    // Check if buffer has been decoded up to target_pts
    auto frame = frame_buffer_.back();
    return frame->pts >= target_pts;
  });

  if (stop_requested_.load() || decode_failed_.load()) {
    lock.unlock();
    ThrowIfUnavailable();
  }
  if (!frame_found) {
    throw timeout_error("VideoSource::GetPrevFrame() timed out");
  }

  // Find the frame closest to but not exceeding target_pts
  size_t target_index = 0;
  for (int i = (int)frame_buffer_.size() - 1; i >= 0; i--) {
    if (frame_buffer_[i]->pts <= target_pts) {
      target_index = i;
      break;
    }
  }
  SPDLOG_LOGGER_TRACE(Logger, "Get previous frame with pts {} ({:.3f} s)", frame_buffer_[target_index]->pts,
                      frame_buffer_[target_index]->pts * time_base_);

  // Set current index
  current_frame_index_ = target_index;
  // Get current frame
  frame = frame_buffer_[current_frame_index_];
  current_frame_pts_ = frame->pts;

  SPDLOG_LOGGER_TRACE(Logger, "GetPrevFrame frame {}, pts {}. frame_buffer_.size() {}, current_frame_index_ {}",
                      fmt::ptr(frame.get()), frame->pts, frame_buffer_.size(), current_frame_index_);
  return frame;
}

int VideoSource::TimeToFrameSerial(float time_s) {
  if (pts_to_serial_.empty()) {
    BuildKeyFrameIndex();
  }

  float start_time = StartTime();
  float end_time = EndTime();
  if (!std::isnan(start_time)) {
    if (time_s < start_time) {
      time_s = start_time;
    }
  }
  if (!std::isnan(end_time)) {
    if (end_time < time_s) {
      time_s = end_time;
    }
  }

  int64_t target_pts = static_cast<int64_t>(std::llround(static_cast<double>(time_s) / time_base_));

  // Find the frame serial closest to (but not exceeding) target_pts
  int target_serial = -1;
  if (!pts_to_serial_.empty()) {
    auto it = pts_to_serial_.upper_bound(target_pts);
    if (it != pts_to_serial_.begin()) {
      --it;
      target_serial = it->second;
    } else {
      target_serial = it->second;
    }
  }
  return target_serial;
}

int VideoSource::SeekTo(float time_s, int timeout_ms) {
  int target_serial = TimeToFrameSerial(time_s);

  if (target_serial < 0) {
    // Fallback: seek without frame skipping
    int64_t target_pts = static_cast<int64_t>(std::llround(static_cast<double>(time_s) / time_base_));
    IssueSeek(target_pts, 0, timeout_ms);
    return -1;
  }

  SeekToFrameSerial(target_serial, timeout_ms);
  return target_serial;
}

void VideoSource::SeekToFrameSerial(int target_serial, int timeout_ms) {
  if (pts_to_serial_.empty()) {
    BuildKeyFrameIndex();
  }

  // Clamp target frame serial to valid range
  if (target_serial < 0) {
    target_serial = 0;
  } else if (target_serial >= total_frames_) {
    target_serial = total_frames_ - 1;
  }

  // 1. Find the nearest keyframe before the target frame serial
  auto it = keyframe_serial_index_.upper_bound(target_serial);
  int keyframe_serial;
  int64_t keyframe_pts;
  if (it == keyframe_serial_index_.begin()) {
    keyframe_serial = it->first;
    keyframe_pts = it->second;
  } else {
    --it;
    keyframe_serial = it->first;
    keyframe_pts = it->second;
  }

  int frames_to_skip = target_serial - keyframe_serial;

  SPDLOG_LOGGER_TRACE(Logger,
                      "SeekToFrameSerial: target_serial={}, keyframe_serial={}, keyframe_pts={}, frames_to_skip={}",
                      target_serial, keyframe_serial, keyframe_pts, frames_to_skip);

  IssueSeek(keyframe_pts, static_cast<size_t>(frames_to_skip), timeout_ms);
}

void VideoSource::IssueSeek(int64_t start_pts, size_t frames_to_skip, int timeout_ms) {
  uint64_t seq = 0;
  {
    std::unique_lock<std::mutex> lock(seek_mutex_);
    seq = ++seek_seq_;
    seek_request_ = SeekRequest{seq, start_pts, frames_to_skip, true, false, false, false, ""};
    // Wait until the decode thread acknowledges this exact sequence. The whole
    // payload was published under the same lock, so the acknowledgement cannot
    // belong to a different request.
    seek_cv_.wait_for(lock, get_timeout(timeout_ms), [&]() {
      return (seek_request_.seq == seq && seek_request_.completed) || stop_requested_.load() || decode_failed_.load();
    });
  }

  bool completed = false;
  bool failed = false;
  std::string error;
  {
    std::lock_guard<std::mutex> lock(seek_mutex_);
    completed = (seek_request_.seq == seq && seek_request_.completed);
    failed = completed && seek_request_.failed;
    error = seek_request_.error;
  }
  ThrowIfUnavailable();
  if (!completed) {
    throw timeout_error("VideoSource seek timed out waiting for the decode thread to acknowledge the request");
  }
  if (failed) {
    throw std::runtime_error(error.empty() ? "VideoSource seek failed" : error);
  }
}

void VideoSource::WaitForFrameAvailable(int timeout_ms) {
  std::unique_lock<std::mutex> lock(buffer_mutex_);

  std::chrono::milliseconds timeout = get_timeout(timeout_ms);
  buffer_cv_.wait_for(lock, timeout,
                      [this]() { return !frame_buffer_.empty() || stop_requested_.load() || decode_failed_.load(); });

  if (stop_requested_.load() || decode_failed_.load()) {
    lock.unlock();
    ThrowIfUnavailable();
  }

  if ((int)frame_buffer_.size() <= current_frame_index_) {
    SPDLOG_LOGGER_TRACE(Logger, "frame_buffer_.size() {}, current_frame_index_ {}, eof_ {}", frame_buffer_.size(),
                        current_frame_index_, eof_.load());
    if (eof_) {
      throw std::out_of_range("video source meet EOF");
    } else {
      throw timeout_error("timeout");
    }
  }
}

void VideoSource::OpenStream() {
  int ret;
  /* open input file, and allocate format context */
  // Enable scan_all_pmts so MPEG-TS streams declared with private stream_type=0x06
  // (commonly used by Dolby Vision profile 5 .ts files) can be probed and recognized
  // as HEVC. This mirrors the default behavior of the ffmpeg/ffprobe CLI tools.
  AVDictionary *open_opts = nullptr;
  av_dict_set(&open_opts, "scan_all_pmts", "1", AV_DICT_DONT_OVERWRITE);

  // Image sequences via glob patterns: pick the dialect this FFmpeg build actually supports,
  // instead of guessing from a failed open. The pattern_type constant set is version-dependent.
  std::string open_path = filename_;
  bool legacy_escaped = false;
  const bool glob_pattern = has_glob_meta(filename_, legacy_escaped);
  if (glob_pattern) {
    if (image2_has_pattern_type("glob")) {
      open_path = drop_glob_escapes(filename_);
      av_dict_set(&open_opts, "pattern_type", "glob", AV_DICT_DONT_OVERWRITE);
      if (legacy_escaped) {
        Logger->warn("Path '{}' uses the legacy '%*' glob syntax, which this FFmpeg build no longer accepts; "
                     "rewritten to '{}' with pattern_type=glob",
                     filename_, open_path);
      } else {
        Logger->info("Opening '{}' as an image sequence (pattern_type=glob)", open_path);
      }
    } else if (image2_has_pattern_type("glob_sequence")) {
      open_path = add_glob_escapes(drop_glob_escapes(filename_));
      av_dict_set(&open_opts, "pattern_type", "glob_sequence", AV_DICT_DONT_OVERWRITE);
      Logger->info("Opening '{}' as an image sequence (pattern_type=glob_sequence)", open_path);
    } else {
      throw std::runtime_error(
          fmt::format("Path '{}' looks like a glob pattern, but this FFmpeg build has no glob support: "
                      "the image2 demuxer exposes neither pattern_type=glob nor pattern_type=glob_sequence "
                      "(built without HAVE_GLOB). Use a numbered sequence pattern instead, e.g. 'dir/%05d.dpx'.",
                      filename_));
    }
  }

  ret = avformat_open_input(&fmt_ctx_, open_path.c_str(), nullptr, &open_opts);
  av_dict_free(&open_opts);
  if (ret < 0) {
    throw std::runtime_error(fmt::format("Could not open file {}, {}: {}", open_path, ret, ffmpeg_error_string(ret)));
  }

  /* retrieve stream information */
  ret = avformat_find_stream_info(fmt_ctx_, nullptr);
  if (ret < 0) {
    throw std::runtime_error(fmt::format("Could not find stream information, {}: {}", ret, ffmpeg_error_string(ret)));
  }

  // FFmpeg calls glob() with GLOB_NOCHECK, so a pattern matching nothing yields the pattern
  // string itself as the only "file" and opens as a 0x0 stream. Fail loudly instead.
  if (glob_pattern) {
    bool matched = false;
    for (unsigned int i = 0; i < fmt_ctx_->nb_streams; i++) {
      const AVCodecParameters *par = fmt_ctx_->streams[i]->codecpar;
      if (par->width > 0 && par->height > 0) {
        matched = true;
        break;
      }
    }
    if (!matched) {
      throw std::runtime_error(
          fmt::format("Glob pattern '{}' matched no readable image file. Check the directory and extension, "
                      "and quote the pattern (e.g. 'dir/*.dpx') so the shell does not expand it.",
                      open_path));
    }
  }

  /* dump input information to stderr */
  av_dump_format(fmt_ctx_, stream_index_, open_path.c_str(), 0);

  ret = av_find_best_stream(fmt_ctx_, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
  if (ret < 0) {
    throw std::runtime_error(
        fmt::format("Could not find video stream in input file, {}: {}", ret, ffmpeg_error_string(ret)));
  }
  stream_index_ = ret;
  stream_ = fmt_ctx_->streams[stream_index_];

  /* find decoder for the stream */
  const AVCodec *dec = avcodec_find_decoder(stream_->codecpar->codec_id);
  if (!dec) {
    throw std::runtime_error(fmt::format("Failed to find decoder {}", avcodec_get_name(stream_->codecpar->codec_id)));
  }

  /* Allocate a codec context for the decoder */
  dec_ctx_ = avcodec_alloc_context3(dec);
  if (!dec_ctx_) {
    throw std::runtime_error(fmt::format("Failed to allocate the codec context"));
  }

  /* Copy codec parameters from input stream to output codec context */
  ret = avcodec_parameters_to_context(dec_ctx_, stream_->codecpar);
  if (ret < 0) {
    throw std::runtime_error(
        fmt::format("Failed to copy codec parameters to decoder context, {}: {}", ret, ffmpeg_error_string(ret)));
  }

  /* Hardware decoder initialization */
  if (hw_decoder_ != HardwareDecoder::None) {
    // Build the list of hardware device types to try
    std::vector<AVHWDeviceType> hw_types_to_try;
    if (hw_decoder_ == HardwareDecoder::Auto) {
#ifdef __APPLE__
      hw_types_to_try.push_back(AV_HWDEVICE_TYPE_VIDEOTOOLBOX);
#elif defined(__linux__)
      hw_types_to_try.push_back(AV_HWDEVICE_TYPE_VAAPI);
      hw_types_to_try.push_back(AV_HWDEVICE_TYPE_CUDA);
#elif defined(_WIN32)
      hw_types_to_try.push_back(AV_HWDEVICE_TYPE_D3D12VA);
      hw_types_to_try.push_back(AV_HWDEVICE_TYPE_D3D11VA);
      hw_types_to_try.push_back(AV_HWDEVICE_TYPE_DXVA2);
#endif
    } else {
      AVHWDeviceType hw_type = AV_HWDEVICE_TYPE_NONE;
      if (hw_decoder_ == HardwareDecoder::VideoToolbox) {
        hw_type = AV_HWDEVICE_TYPE_VIDEOTOOLBOX;
      } else if (hw_decoder_ == HardwareDecoder::VAAPI) {
        hw_type = AV_HWDEVICE_TYPE_VAAPI;
      } else if (hw_decoder_ == HardwareDecoder::CUDA) {
        hw_type = AV_HWDEVICE_TYPE_CUDA;
      } else if (hw_decoder_ == HardwareDecoder::D3D12VA) {
        hw_type = AV_HWDEVICE_TYPE_D3D12VA;
      } else if (hw_decoder_ == HardwareDecoder::D3D11VA) {
        hw_type = AV_HWDEVICE_TYPE_D3D11VA;
      } else if (hw_decoder_ == HardwareDecoder::DXVA2) {
        hw_type = AV_HWDEVICE_TYPE_DXVA2;
      }
      if (hw_type != AV_HWDEVICE_TYPE_NONE) {
        hw_types_to_try.push_back(hw_type);
      }
    }

    // Try each hardware device type in order until one succeeds
    for (AVHWDeviceType hw_type : hw_types_to_try) {
      ret = av_hwdevice_ctx_create(&hw_device_ctx_, hw_type, nullptr, nullptr, 0);
      if (ret < 0) {
        Logger->warn("Failed to create hw device {}: {}", av_hwdevice_get_type_name(hw_type), ffmpeg_error_string(ret));
        hw_device_ctx_ = nullptr;
        continue;
      }
      Logger->debug("Using hardware decoder: {}", av_hwdevice_get_type_name(hw_type));
      dec_ctx_->hw_device_ctx = av_buffer_ref(hw_device_ctx_);
      break;
    }
    if (!hw_device_ctx_) {
      Logger->debug("All hardware decoders failed, falling back to software decoding");
    }
  }

  /* Enable multi-threaded decoding.
   * Hardware decoders cap the number of in-flight pictures per VAAPI/VDPAU
   * context; beyond that the driver returns VA_STATUS_ERROR_MAX_NUM_EXCEEDED and
   * every picture after the limit fails to decode. FFmpeg documents 16 as the
   * recommended upper bound, which is what its own CLI uses, so clamp the
   * hardware path only. Software decoding keeps the full thread count.
   */
  dec_ctx_->thread_count = decode_threads_; // 0 means auto-detect
  if (hw_device_ctx_) {
    constexpr int kMaxHwDecodeThreads = 16;
    if (dec_ctx_->thread_count > kMaxHwDecodeThreads) {
      SPDLOG_LOGGER_DEBUG(Logger, "Clamping decode threads from {} to {} for hardware decoding", dec_ctx_->thread_count,
                          kMaxHwDecodeThreads);
      dec_ctx_->thread_count = kMaxHwDecodeThreads;
    }
  }
  dec_ctx_->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;

  /* Set extra_hw_frames to avoid "Static surface pool size exceeded" errors.
   * The hardware surface pool must be large enough to hold:
   *   - reference frames used by the codec (up to 16 for H.264)
   *   - frames held by each decode thread
   *   - frames cached in the application-level frame_buffer_ (max_cached_frames_)
   *   - a safety margin for the filter graph and display pipeline
   */
  if (hw_device_ctx_) {
    int thread_count = dec_ctx_->thread_count > 0 ? dec_ctx_->thread_count : std::thread::hardware_concurrency();
    int extra = 16 /* max ref frames */ + thread_count + static_cast<int>(max_cached_frames_) + 8 /* safety margin */;
    dec_ctx_->extra_hw_frames = extra;
    SPDLOG_LOGGER_TRACE(Logger, "Setting extra_hw_frames to {} (ref=16, threads={}, cache={}, margin=8)", extra,
                        thread_count, max_cached_frames_);
  }

  /* Init the decoders */
  ret = avcodec_open2(dec_ctx_, dec, nullptr);
  if (ret < 0) {
    throw std::runtime_error(fmt::format("Failed to open codec, {}: {}", ret, ffmpeg_error_string(ret)));
  }
}

void VideoSource::ParseMediaProps() {}

/**
 * @brief Build keyframe index
 */
void VideoSource::BuildKeyFrameIndex() {
  keyframe_index_.clear();
  pts_to_serial_.clear();
  keyframe_serial_index_.clear();

  // Use a separate AVFormatContext for scanning to avoid contention with the decode thread
  AVFormatContext *scan_ctx = nullptr;
  int ret = avformat_open_input(&scan_ctx, filename_.c_str(), nullptr, nullptr);
  if (ret < 0) {
    Logger->error("BuildKeyFrameIndex: could not open file {}: {}", filename_, ffmpeg_error_string(ret));
    return;
  }
  ret = avformat_find_stream_info(scan_ctx, nullptr);
  if (ret < 0) {
    Logger->error("BuildKeyFrameIndex: could not find stream info: {}", ffmpeg_error_string(ret));
    avformat_close_input(&scan_ctx);
    return;
  }

  AVPacket *packet = av_packet_alloc();

  int64_t start_pts = std::numeric_limits<int64_t>::max();
  int64_t end_pts = std::numeric_limits<int64_t>::min();

  // Collect all PTS values and record which ones are keyframes.
  // av_read_frame() returns packets in decode (DTS) order, which differs from
  // display (PTS) order for videos with B-frames.  We therefore collect first
  // and assign serial numbers by PTS order afterwards.
  std::set<int64_t> keyframe_pts_set;

  while (av_read_frame(scan_ctx, packet) >= 0) {
    if (packet->stream_index == stream_index_) {
      if (packet->pts != AV_NOPTS_VALUE) {
        // Insert PTS into the map with a placeholder serial (will be reassigned)
        pts_to_serial_[packet->pts] = 0;

        if (packet->flags & AV_PKT_FLAG_KEY) {
          keyframe_index_[packet->pts] = packet->pos;
          keyframe_pts_set.insert(packet->pts);
        }
        start_pts = std::min(start_pts, packet->pts);
        end_pts = std::max(end_pts, packet->pts);
      }
    }
    av_packet_unref(packet);
  }

  av_packet_free(&packet);
  avformat_close_input(&scan_ctx);

  // Assign serial numbers in PTS (display) order.
  // std::map iterates in key order, so pts_to_serial_ is already sorted by PTS.
  int serial = 0;
  for (auto &[pts, s] : pts_to_serial_) {
    s = serial;
    if (keyframe_pts_set.count(pts)) {
      keyframe_serial_index_[serial] = pts;
    }
    serial++;
  }

  total_frames_ = serial;

  Logger->debug("Built keyframe index: {} keyframes, {} total frames", keyframe_serial_index_.size(), total_frames_);

  start_pts_ = start_pts;
  end_pts_ = end_pts;
}

void VideoSource::AllInOneThread() {
  // Set thread name for debugging
#ifdef __APPLE__
  pthread_setname_np("VideoSource::AllInOneThread()");
#elif defined(__linux__)
  pthread_setname_np(pthread_self(), "VideoSource::AllInOneThread()");
#endif

  AVPacket *packet = nullptr;
  AVFrame *frame = nullptr;
  AVFrame *filt_frame = nullptr;
  AVFrame *tmp_frame = nullptr;
  bool packet_pending = false;
  int ret;
  // Demuxers may position one frame before the requested keyframe (observed
  // with the rawvideo/yuv4mpegpipe demuxer). Discard decoded frames whose PTS is
  // still before the seek target before applying the frame-skip counter, so the
  // first filtered frame is the requested one on every container.
  bool waiting_min_pts = false;
  int64_t min_pts = AV_NOPTS_VALUE;

  try {
    packet = av_packet_alloc();
    frame = av_frame_alloc();
    filt_frame = av_frame_alloc();
    tmp_frame = av_frame_alloc();
    if (!packet || !frame || !filt_frame || !tmp_frame) {
      throw std::runtime_error("Could not allocate frame or packet");
    }

    while (decoding_active_) {
      std::this_thread::sleep_for(std::chrono::milliseconds(kUpdateIntervalMS));

      // Take a consistent snapshot of the pending seek request. The payload and
      // the sequence number were published together under seek_mutex_, so the
      // acknowledgement below belongs to exactly this request.
      SeekRequest req;
      {
        std::lock_guard<std::mutex> lock(seek_mutex_);
        if (seek_request_.pending) {
          req = seek_request_;
        }
      }
      if (req.pending) {
        const int seek_ret = av_seek_frame(fmt_ctx_, stream_index_, req.start_pts, AVSEEK_FLAG_BACKWARD);
        const bool failed = (seek_ret < 0);
        std::string error;
        if (failed) {
          error = fmt::format("av_seek_frame failed, {}: {}", seek_ret, ffmpeg_error_string(seek_ret));
          Logger->error("{}: {}", filename_, error);
        } else {
          // Reset decoder state only after a real seek succeeded.
          avcodec_flush_buffers(dec_ctx_);
          packet_pending = false;
          eof_ = false;
          avfilter_graph_free(&graph_);
          {
            std::lock_guard<std::mutex> lock(buffer_mutex_);
            frame_buffer_.clear();
            current_frame_index_ = -1;
            current_frame_pts_ = 0;
            have_seeked_ = true;
          }
          start_frame_serial_ = req.frames_to_skip;
          min_pts = req.start_pts;
          waiting_min_pts = true;
        }

        {
          std::lock_guard<std::mutex> lock(seek_mutex_);
          if (seek_request_.seq == req.seq && seek_request_.pending) {
            seek_request_.pending = false;
            seek_request_.completed = true;
            seek_request_.failed = failed;
            seek_request_.error = error;
          }
        }
        seek_cv_.notify_all();

        if (failed) {
          // Propagate the seek failure to every consumer instead of pretending
          // the seek completed.
          {
            std::lock_guard<std::mutex> lock(buffer_mutex_);
            decode_error_ = std::make_exception_ptr(std::runtime_error(error));
            decode_failed_ = true;
          }
          buffer_cv_.notify_all();
          decoding_active_ = false;
          break;
        }
      }

      if (eof_) {
        continue;
      }

      // Check if buffer size is sufficient
      size_t buffer_size;
      {
        std::lock_guard<std::mutex> lock(buffer_mutex_);
        buffer_size = frame_buffer_.size();
      }

      // If buffer is full, wait
      if (buffer_size >= max_cached_frames_) {
        continue;
      }

      ret = DecodeNextFrame(frame, packet, packet_pending);
      if (AVERROR_EOF == ret) {
      } else if (ret < 0) {
        throw std::runtime_error(fmt::format("Error in decoding, {}: {}", ret, ffmpeg_error_string(ret)));
      }

      // Drop frames that the demuxer returned before the requested keyframe.
      if (waiting_min_pts) {
        if (AVERROR_EOF != ret && frame->pts != AV_NOPTS_VALUE && frame->pts < min_pts) {
          av_frame_unref(frame);
          continue;
        }
        waiting_min_pts = false;
      }

      // Skip filter processing to speed up frame seeking
      if (start_frame_serial_ > 0) {
        if (AVERROR_EOF != ret) {
          av_frame_unref(tmp_frame);
          av_frame_move_ref(tmp_frame, frame);
          start_frame_serial_--;
          continue;
        } else {
          // If EOF is reached, stop skipping and keep the last frame for display
          ret = 0;
          av_frame_move_ref(frame, tmp_frame);
          start_frame_serial_ = 0;
        }
      }

      if (AVERROR_EOF != ret) {
        ResolveMatrix(frame);
      }
      if (!graph_) {
        if (AVERROR_EOF != ret) {
          std::lock_guard<std::mutex> lock(buffer_mutex_);
          if (decoded_frame_string_.empty()) {
            decoded_frame_string_ = FrameString(frame, true);
            decoded_frame_key_ = FrameString(frame, false);
          }
        }
        CreateFilterGraph(frame);
      }
      ret = FilterNextFrame(filt_frame, AVERROR_EOF == ret ? nullptr : frame);
      if (AVERROR_EOF == ret) {
        Logger->trace("av_buffersink_get_frame() returned EOF");
        eof_ = true;
      } else if (ret < 0) {
        throw std::runtime_error(fmt::format("Error in filtering, {}: {}", ret, ffmpeg_error_string(ret)));
      } else if (0 <= ret) {
        // Drop the display matrix before the frame reaches libplacebo, which
        // would otherwise rotate it in pl_frame_from_avframe(). With autorotate
        // the filter graph has already turned the pixels upright, and libavfilter
        // does not update the tag (transpose keeps it), so libplacebo would
        // rotate a second time. With --no-autorotate the tag is ignored on
        // purpose. In both cases eyeq sizes the window and canvas from the
        // filtered frame, which only matches what is drawn if nothing rotates
        // after the filter graph.
        av_frame_remove_side_data(filt_frame, AV_FRAME_DATA_DISPLAYMATRIX);
        std::lock_guard<std::mutex> lock(buffer_mutex_);
        // Frame may be shared across threads; use shared_ptr for management
        frame_buffer_.push_back(std::shared_ptr<AVFrame>(filt_frame, AVFrameDeleter()));
        SPDLOG_LOGGER_TRACE(Logger, "pushed frame {} pts {}", fmt::ptr(filt_frame), filt_frame->pts);
        buffer_cv_.notify_all(); // Notify waiting threads
      }
      filt_frame = av_frame_alloc();
    }

  } catch (...) {
    // Never let an exception escape the decode thread (std::terminate). Store
    // it for the consumer and wake every waiter so they can observe the failure
    // or the cancellation instead of blocking until timeout.
    {
      std::lock_guard<std::mutex> lock(buffer_mutex_);
      decode_error_ = std::current_exception();
      decode_failed_ = true;
    }
    decoding_active_ = false;
    buffer_cv_.notify_all();
    seek_cv_.notify_all();
  }

  av_frame_free(&frame);
  av_frame_free(&filt_frame);
  av_frame_free(&tmp_frame);
  av_packet_free(&packet);
}

int VideoSource::DecodeNextFrame(AVFrame *out, AVPacket *packet, bool &packet_pending) {
  int ret;

  while (true) {
    if (packet_pending) {
      packet_pending = false;
    } else {
      ret = av_read_frame(fmt_ctx_, packet);
      if (AVERROR_EOF == ret) {
        // Logger->debug("av_read_frame() returned EOF");
      } else if (ret < 0) {
        Logger->error("Error while reading from file, {}: {}", ret, ffmpeg_error_string(ret));
        return ret;
      }

      if (packet->stream_index != stream_index_) {
        av_packet_unref(packet);
        continue;
      }
      // SPDLOG_LOGGER_TRACE(Logger, "read packet pts {}", packet->pts);
    }

    ret = avcodec_send_packet(dec_ctx_, packet);
    if (AVERROR(EAGAIN) == ret) {
      SPDLOG_LOGGER_TRACE(Logger, "send packet get EAGAIN, need to receive frame first");
      packet_pending = true;
    } else if (AVERROR_EOF == ret) {
      SPDLOG_LOGGER_TRACE(Logger, "send packet get EOF");
    } else if (ret < 0) {
      Logger->error("Error while sending a packet to the decoder: {}", ffmpeg_error_string(ret));
      return ret;
    } else {
      SPDLOG_LOGGER_TRACE(Logger, "send packet pts {}", packet->pts);
    }
    if (!packet_pending) {
      av_packet_unref(packet);
    }

    ret = avcodec_receive_frame(dec_ctx_, out);
    if (0 == ret) {
      // NOTE: Need to support raw streams
      out->pts = out->best_effort_timestamp;
      SPDLOG_LOGGER_TRACE(Logger, "decoded frame with pts {}", out->pts);
    } else if (AVERROR(EAGAIN) == ret) {
      SPDLOG_LOGGER_TRACE(Logger, "receive frame get EAGAIN, need to send packet again");
      if (packet_pending) {
        SPDLOG_LOGGER_TRACE(Logger, "avcodec_receive_frame() and avcodec_send_packet() both returned EAGAIN,"
                                    " which is not an API violation. we need to receive more frames.");
      }
      continue;
    } else if (AVERROR_EOF == ret) {
      Logger->trace("avcodec_receive_frame() returned EOF");
    } else {
      Logger->error("Error while receiving a frame from the decoder, {}: {}", ret, ffmpeg_error_string(ret));
    }
    return ret;
  }

  throw std::runtime_error("Unreachable code");
}

int VideoSource::FilterNextFrame(AVFrame *out, AVFrame *in) {
  int ret;
  ret = av_buffersrc_add_frame_flags(filt_in_, in, AV_BUFFERSRC_FLAG_KEEP_REF);
  if (ret < 0) {
    av_frame_unref(in);
    Logger->error("Error while feeding the filtergraph, {}: {}", ret, ffmpeg_error_string(ret));
    return ret;
  }

  return av_buffersink_get_frame(filt_out_, out);
}

void VideoSource::CreateFilterGraph(const AVFrame *frame) {
  // Print actual decoded frame format to confirm hardware decoding status
  bool is_hardware = frame->hw_frames_ctx != nullptr;
  hw_decode_enabled_ = is_hardware; // Record whether hardware decoding is actually used
  Logger->debug("{}: decoded frame format: {}{}", filename_,
                av_get_pix_fmt_name(static_cast<AVPixelFormat>(frame->format)),
                is_hardware ? " (hardware)" : " (software)");

  AVFilterGraph *graph = nullptr;

  graph = avfilter_graph_alloc();
  if (!graph) {
    throw std::runtime_error("Could not allocate filter graph");
  }

  char sws_flags[] = "flags=spline+full_chroma_int+accurate_rnd+full_chroma_inp:";
  graph->scale_sws_opts = av_strdup(sws_flags);

  AVCodecParameters *codecpar = stream_->codecpar;

  // create source filter
  AVFilterContext *filt_src = avfilter_graph_alloc_filter(graph, avfilter_get_by_name("buffer"), "buffer");
  if (!filt_src) {
    throw std::runtime_error("Could not allocate buffer source");
  }
  AVBufferSrcParameters *par = av_buffersrc_parameters_alloc();
  AVRational fr = av_guess_frame_rate(fmt_ctx_, stream_, nullptr);
  par->format = frame->format;
  par->time_base = stream_->time_base;
  par->width = frame->width;
  par->height = frame->height;
  par->sample_aspect_ratio = codecpar->sample_aspect_ratio;
  par->color_space = frame->colorspace;
  par->color_range = frame->color_range;
  par->frame_rate = fr;
  par->hw_frames_ctx = frame->hw_frames_ctx;
  if (av_buffersrc_parameters_set(filt_src, par) < 0) {
    throw std::runtime_error("Could not set buffer source parameters");
  }
  if (avfilter_init_dict(filt_src, nullptr) < 0) {
    throw std::runtime_error("Could not init source filter");
  }

  // create sink filter
  AVFilterContext *filt_out = avfilter_graph_alloc_filter(graph, avfilter_get_by_name("buffersink"), "buffersink");
  if (!filt_out) {
    throw std::runtime_error("Could not allocate buffer sink");
  }
  if (avfilter_init_dict(filt_out, nullptr) < 0) {
    throw std::runtime_error("Could not init sink filter");
  }

  // Display rotation (the container/codec display matrix, attached to every
  // frame by the decoder) is applied here, before the user filter, the same way
  // the ffmpeg CLI does it. The user filter then sees upright frames, and the
  // filtered frame size is the size eyeq builds its window and canvas from.
  std::string rotate_filter;
  if (const AVFrameSideData *sd = av_frame_get_side_data(frame, AV_FRAME_DATA_DISPLAYMATRIX)) {
    const auto *matrix = reinterpret_cast<const int32_t *>(sd->data);
    const std::string filter = AutorotateFilter(matrix);
    if (!filter.empty()) {
      if (autorotate_) {
        rotate_filter = filter;
      }
      if (!rotation_logged_) {
        // Same angle convention as ffprobe ("rotation of N degrees", counterclockwise)
        const double degrees = av_display_rotation_get(matrix);
        if (autorotate_) {
          Logger->info("{}: display matrix rotation {:.0f} degrees, applied with {}; use --no-autorotate to show the "
                       "decoded orientation",
                       filename_, degrees, filter);
        } else {
          Logger->info("{}: display matrix rotation {:.0f} degrees ignored (--no-autorotate)", filename_, degrees);
        }
        rotation_logged_ = true;
      }
    }
  }

  std::string effective_filter = rotate_filter;
  if (!filter_graph_.empty()) {
    effective_filter += (effective_filter.empty() ? "" : ",") + filter_graph_;
  }

  // Auto-append format=rgb48le when texture format is incompatible with libplacebo.
  // This must run before the hwdownload insertion below: a software format filter
  // cannot consume hardware frames, so the fallback only becomes valid once the
  // hardware frames are downloaded first.
  if (need_format_fallback_.load()) {
    if (effective_filter.empty()) {
      effective_filter = "format=rgb48le";
    } else {
      effective_filter += ",format=rgb48le";
    }
    format_fallback_applied_ = true;
    need_format_fallback_.store(false);
    Logger->warn("{}: auto-appending format=rgb48le filter to handle incompatible texture format", filename_);
  }

  // Software filters need system-memory frames: download hardware frames first.
  //
  // This is required, not optional, whenever hardware decoding is in use: the
  // filtered frames are cached in frame_buffer_ and fed to the renderer, so any
  // frame still resident as a hardware surface keeps that surface checked out.
  // With 32 cached frames the VAAPI surface pool runs dry, vaBeginPicture()
  // returns VA_STATUS_ERROR_MAX_NUM_EXCEEDED, and the decoder hands back
  // surfaces holding stale data, which showed up as corrupted output. Downloading
  // here returns each surface to the pool immediately and keeps the cache in
  // system memory, at the cost of one GPU->CPU copy per frame. This mirrors
  // mpv's hwdec=vaapi-copy. It also runs when the user supplied no filter, since
  // the cache depth - not the filter - is what exhausts the pool.
  if (frame->hw_frames_ctx) {
    AVHWFramesContext *hw_frames = (AVHWFramesContext *)frame->hw_frames_ctx->data;
    const char *sw_fmt_name = av_get_pix_fmt_name(hw_frames->sw_format);
    if (filter_graph_.find("hwdownload") != std::string::npos) {
      // The user filter already downloads; do not add a second one.
      Logger->debug("{}: user filter already contains hwdownload, not inserting another", filename_);
    } else if (effective_filter.empty()) {
      effective_filter = fmt::format("hwdownload,format={}", sw_fmt_name);
      Logger->debug("Auto-inserted hwdownload for hardware frames, effective filter: {}", effective_filter);
    } else {
      effective_filter = fmt::format("hwdownload,format={},{}", sw_fmt_name, effective_filter);
      Logger->debug("Auto-inserted hwdownload for hardware frames, effective filter: {}", effective_filter);
    }
  }

  int nb_filters = graph->nb_filters;
  AVFilterInOut *outputs = nullptr, *inputs = nullptr;
  if (!effective_filter.empty()) {
    outputs = avfilter_inout_alloc();
    inputs = avfilter_inout_alloc();
    if (!outputs || !inputs) {
      throw std::runtime_error("Could not allocate filter i/o context");
    }

    outputs->name = av_strdup("in");
    outputs->filter_ctx = filt_src;
    outputs->pad_idx = 0;
    outputs->next = nullptr;

    inputs->name = av_strdup("out");
    inputs->filter_ctx = filt_out;
    inputs->pad_idx = 0;
    inputs->next = nullptr;

    if (avfilter_graph_parse_ptr(graph, effective_filter.c_str(), &inputs, &outputs, nullptr) < 0) {
      throw std::runtime_error("Could not parse filter graph");
    }
  } else {
    if (avfilter_link(filt_src, 0, filt_out, 0) < 0) {
      throw std::runtime_error("Could not link filters");
    }
  }

  /* Reorder the filters to ensure that inputs of the custom filters are merged first */
  for (unsigned i = 0; i < graph->nb_filters - nb_filters; i++) {
    FFSWAP(AVFilterContext *, graph->filters[i], graph->filters[i + nb_filters]);
  }

  if (avfilter_graph_config(graph, nullptr) < 0) {
    throw std::runtime_error("Could not configure filter graph");
  }

  graph_ = graph;
  filt_in_ = filt_src;
  filt_out_ = filt_out;
  {
    std::lock_guard<std::mutex> lock(buffer_mutex_);
    effective_filter_ = effective_filter;
  }

  avfilter_inout_free(&outputs);
  avfilter_inout_free(&inputs);
  av_freep(&par);
}

bool VideoSource::RequestFormatFallback() {
  // User filter already contains format=, do not override
  if (filter_graph_.find("format=") != std::string::npos) {
    Logger->warn("{}: user filter already contains format specifier, skipping auto format fallback", filename_);
    return false;
  }
  // Already attempted fallback, do not retry
  if (need_format_fallback_.load() || format_fallback_applied_.load()) {
    Logger->error("{}: format fallback already attempted, giving up", filename_);
    return false;
  }
  need_format_fallback_.store(true);
  // The caller performs an explicit re-seek through IssueSeek after requesting
  // the fallback, so the rebuilt filter graph produces frames at the current
  // position instead of relying on a side-effect flag.
  return true;
}

void VideoSource::CleanupOldFrames() {
  assert(current_frame_index_ >= 0);

  // If current frame index exceeds queue midpoint, clean up front portion to save memory
  if (current_frame_index_ > (int)max_cached_frames_ / 2) {
    size_t frames_to_remove = current_frame_index_ - max_cached_frames_ / 4;
    if (frames_to_remove > 0) {
      frame_buffer_.erase(frame_buffer_.begin(), frame_buffer_.begin() + frames_to_remove);
      current_frame_index_ -= frames_to_remove;
    }
    SPDLOG_LOGGER_TRACE(Logger, "After cleanup, frame_buffer_.size() {}, current_frame_index_ {}", frame_buffer_.size(),
                        current_frame_index_);
  }
}

int64_t VideoSource::FindNearestKeyframePts(int64_t target_pts) {
  if (keyframe_index_.empty()) {
    BuildKeyFrameIndex();
  }

  // Find the first keyframe with PTS greater than target
  auto it = keyframe_index_.upper_bound(target_pts);

  // If not found, or it is the first keyframe
  if (it == keyframe_index_.begin()) {
    // No earlier keyframe
    if (keyframe_index_.begin()->first > target_pts) {
      return -1;
    }
    return keyframe_index_.begin()->first;
  }

  // Move backward to get the previous keyframe (PTS <= target)
  --it;
  return it->first;
}

void VideoSource::ThrowIfUnavailable() {
  if (decode_failed_.load()) {
    std::exception_ptr error;
    {
      std::lock_guard<std::mutex> lock(buffer_mutex_);
      error = decode_error_;
    }
    if (error) {
      std::rethrow_exception(error);
    }
  }
  if (stop_requested_.load()) {
    throw stopped_error(fmt::format("{}: stopped while waiting for frames", filename_));
  }
}
