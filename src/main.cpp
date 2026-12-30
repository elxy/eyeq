#include <signal.h>

#ifdef _WIN32
#include <windows.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <sstream>
#include <thread>
#include <vector>

extern "C" {
#include <libavutil/log.h>
#include <libavutil/frame.h>
}
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include "CLI11.hpp"
#include "version.h"
#include "log.hpp"
#include "utils.hpp"
#include "sync_player.hpp"
#include "display/window.hpp"
#include "display/canvas_geometry.hpp"
#include "display/display_coordinator.hpp"
#include "display/render.hpp"
#include "display/video_frame.hpp"
#include "display/platform_activate.h"

#ifdef EYEQ_ENABLE_DECKLINK
#include "output/decklink/monitor_mode.hpp"
#include "output/decklink_backend.hpp"
#include "output/monitor_cli.hpp"
#include "output/monitor_output.hpp"
#endif

#include <libplacebo/colorspace.h>

using namespace EYEQ;

struct EyeQArgs {
  std::vector<std::string> videos;  // All video paths, indexed by ID
  std::vector<std::string> filters; // Filters corresponding to each video
  int main_id;
  std::optional<int> ref_id;
  std::string default_filter; // Global default filter
  std::string filter_sep;     // Per-video filter separator
  bool autorotate;            // Apply the display matrix before the per-video filter

  DisplayMode display_mode;
  float flicker_interval;
  std::optional<float> amplify;
  int win_w, win_h;
  int grid_w, grid_h;
  bool full_screen;

  HighDpiMode high_dpi_mode;
  ScaleMethod scale_method;
  ScaleMethod plane_scale_method;

  float seek_to;
  size_t seek_to_frame;

  bool save_in_source;
  std::string save_format;
  std::string save_render_format;

  LoggingLevel log_level;
  HardwareDecoder hardware_decoder;

  // Single SDR reference white (nits). Applied to the source interpretation when the
  // main video is HDR and to the monitor mapping/wire when monitoring; a pure SDR
  // desktop is unaffected. Replaces --sdr-white-on-hdr and --monitor-sdr-white.
  double reference_white;
  bool reference_white_set;
  bool hdrvivid_render;            // Apply HDR Vivid 1.0 dynamic metadata on the GPU
  double target_display_nits;      // Mapping target peak (nits) for TargetKind::HdrNits
  bool target_display_set;         // Whether --target-display-nits was explicitly passed
  std::string target_display_spec; // Raw --target-display-nits value: nits or 'sdr'
  TargetKind target_kind;          // None without --target-display-nits (no default target)
  ToneMapping tone_mapping;        // --tone-mapping; system without a target, spline with one
  bool tone_mapping_set;           // Whether --tone-mapping was explicitly passed
  double default_mastering_nits;   // Mastering peak (nits) for HDR sources that have none
  bool default_mastering_nits_set; // Whether --default-mastering-nits was explicitly passed
  bool hardware_decoder_set;       // Whether --hardware-decoder was explicitly passed

#ifdef EYEQ_ENABLE_DECKLINK
  // External monitoring (SDK-enabled builds only). --monitor-device enables it;
  // --monitor-mode/--monitor-connection/--monitor-color default to 'auto'. All
  // values are validated (and every auto choice resolved and logged) before any
  // output is enabled. The monitor target is the comparison baseline and is the
  // same --target-display-nits peak used in every other mode.
  std::optional<std::string> monitor_device; // 'auto', index:<n> or id:<persistent-id>
  std::optional<std::string> monitor_mode;   // 'auto', WxH@N or WxH@N/D
  std::string monitor_connection = "auto";
  std::string monitor_pixel_format = "v210";
  std::string monitor_color_target = "auto"; // auto, sdr709 or pq2020
  bool monitor_status = false;               // print the device/mode catalog and exit
#endif
};

void print_version([[maybe_unused]] int count) {
  std::cout << "eyeq version: " << VERSION_TAG << std::endl;
  exit(0);
}

void parse_size(int &w, int &h, const std::string str) {
  std::stringstream ss(str);
  char x;
  ss >> w >> x >> h;
  if ('x' != x) {
    throw std::invalid_argument("Invalid format: expected 'x' as separator");
  }
}

static std::string generate_title(const struct EyeQArgs &args, const std::vector<int> &ids) {
  if (DisplayMode::Slide != args.display_mode) {
    return args.videos[ids[0]];
  }

  return args.videos[ids[0]] + " | " + args.videos[ids[1]];
}

static void parse_args(struct EyeQArgs &args, int argc, char **argv) {
  CLI::App app{"EyeQ — a multi-video subjective quality comparison tool focused on lossless or near-lossless visual "
               "assessment. Supports HDR10, Dolby Vision (Profile 5/8), HDR Vivid, image sequences, and DeckLink "
               "monitoring."};
  argv = app.ensure_utf8(argv);
  app.usage("Comparing videos (slide mode for 2 videos, fill mode otherwise):\n"
            "  eyeq <video_a> <video_b> [more_videos...]\n"
            "Comparing with a reference video:\n"
            "  eyeq --ref <reference> <video_a> [more_videos...]");

  app.footer("CONTROL KEYS:\n"
             "  - 0-9: Switch to corresponding video (triggers on key release)\n"
             "  - R: Show the reference video (hold; releases back on key up)\n"
             "  - T: Swap the left and right videos (hold; releases back on key up)\n"
             "  - Space: Pause / Play\n"
             "  - → / ←: Seek forward / backward 1 second\n"
             "  - ↓ / ↑: Seek forward / backward 5 seconds\n"
             "  - ] / Page Down, [ / Page Up: Seek forward / backward 60 seconds\n"
             "  - Shift + ] / End, Shift + [ / Home: Seek forward / backward 10000 seconds\n"
             "  - A / D: Step backward / forward 1 frame\n"
             "  - N + A / D / arrows / ] / [ / F5: Single-video step, seek, or reset offset (hold digit key N)\n"
             "  - F5: Reset all video offsets (re-align with main video)\n"
             "  - Ctrl + S: Save current source frame (PNG)\n"
             "  - Ctrl + E: Save rendered frame (DPX)\n"
             "  - Shift + S: Seek to relative time at cursor X position\n"
             "  - I: Toggle OSD (On-Screen Display)\n"
             "  - H / ?: Toggle on-screen hotkey help\n"
             "  - Mouse wheel: Zoom video (centered on cursor)\n"
             "  - Middle mouse drag: Pan video\n"
             "  - Z: Reset zoom and position (fit to window)\n"
             "  - X: Force refresh\n"
             "  - F: Toggle fullscreen\n"
             "  - Esc: Close help / leave fullscreen / quit\n"
             "  - Q: Quit");

  app.add_flag_function("--version", print_version, "Print the version of this program");
  std::vector<std::string> videos;
  auto option_videos =
      app.add_option<std::vector<std::string>>("videos", videos, "Video files or image sequences to compare (1-10)")
          ->expected(1, 10)
          ->required();
  auto option_ref = app.add_flag("--ref", "Specify the reference video (press R to view; defaults to main video)")
                        ->multi_option_policy(CLI::MultiOptionPolicy::Throw)
                        ->group("Comparison & Display");
  auto option_main =
      app.add_flag("--main", "Specify the main video (other videos align to its resolution and color space)")
          ->multi_option_policy(CLI::MultiOptionPolicy::Throw)
          ->group("Comparison & Display");

  app.add_option("--filter", args.default_filter,
                 "Default FFmpeg video filter applied to videos without a per-video filter")
      ->group("Filters & Orientation");
  app.add_option("--filter-sep", args.filter_sep, "Separator for per-video filter in video path (default: @)")
      ->group("Filters & Orientation");
  app.add_flag("!--no-autorotate", args.autorotate,
               "Do not apply the display rotation (display matrix); show the decoded orientation")
      ->group("Filters & Orientation");

  std::optional<DisplayMode> display_mode;
  std::map<std::string, DisplayMode> dm_map{
      {"fill", DisplayMode::Fill}, {"slide", DisplayMode::Slide}, {"grid", DisplayMode::Grid}};
  app.add_option("--display-mode", display_mode,
                 "Display mode: fill, slide, or grid (default: slide for 2 videos, fill otherwise)")
      ->transform(CLI::CheckedTransformer(dm_map, CLI::ignore_case))
      ->option_text("{fill,slide,grid}")
      ->group("Comparison & Display");
  app.add_option("--flicker", args.flicker_interval,
                 "Reference flicker interval in seconds during playback (<= 0 disables flicker)")
      ->group("Comparison & Display");
  app.add_option("--amplify", args.amplify,
                 "Scale pixel differences relative to the reference video (> 1 amplifies, < 1 attenuates)")
      ->needs(option_ref)
      ->group("Comparison & Display");

  auto *option_window_size =
      app.add_option_function<std::string>(
             "--window-size", [&args](const std::string &s) { parse_size(args.win_w, args.win_h, s); },
             "Window resolution, e.g. 1920x1080 (default: auto)")
          ->group("Comparison & Display");
  app.add_option_function<std::string>(
         "--grid-size", [&args](const std::string &s) { parse_size(args.grid_w, args.grid_h, s); },
         "Columns and rows in grid mode, e.g. 2x2 (default: auto)")
      ->group("Comparison & Display");
  auto *option_full_screen = app.add_flag("--full-screen", args.full_screen,
                                          "Start in borderless fullscreen (desktop resolution, no mode switch)")
                                 ->group("Comparison & Display");
  option_full_screen->excludes(option_window_size);

  app.add_option("--reference-white", args.reference_white,
                 "SDR reference white in nits (default: 203, ITU-R BT.2408). Used when placing SDR into HDR output "
                 "and as the SDR monitor white when monitoring")
      ->check(CLI::PositiveNumber)
      ->group("HDR & Color");
  app.add_flag("--hdrvivid-render", args.hdrvivid_render,
               "Apply HDR Vivid 1.0 dynamic metadata curve on the GPU (requires --target-display-nits)")
      ->group("HDR & Color");
  app.add_option("--target-display-nits", args.target_display_spec,
                 "Mapping target: peak luminance in nits (HDR display, PQ output) or 'sdr' (SDR display, SDR output). "
                 "Also sets the HDR Vivid target luminance and DeckLink monitor peak. No default: without it EyeQ "
                 "leaves mapping to the system (see --tone-mapping)")
      ->option_text("<nits|sdr>")
      ->group("HDR & Color");
  std::map<std::string, ToneMapping> tone_mapping_map{{"system", ToneMapping::System},
                                                      {"clip", ToneMapping::Clip},
                                                      {"clip-rgb", ToneMapping::ClipRgb},
                                                      {"spline", ToneMapping::Spline}};
  app.add_option("--tone-mapping", args.tone_mapping,
                 "How EyeQ maps luminance above the target: 'system' (default without --target-display-nits; system "
                 "maps output), 'clip' (hue-preserving), 'clip-rgb' (per-channel), or 'spline' (highlight roll-off; "
                 "default with --target-display-nits). Does not affect --hdrvivid-render")
      ->transform(CLI::CheckedTransformer(tone_mapping_map, CLI::ignore_case))
      ->option_text("{system,clip,clip-rgb,spline}")
      ->group("HDR & Color");
  app.add_option("--default-mastering-nits", args.default_mastering_nits,
                 "Mastering display peak in nits for HDR sources without one (e.g. DPX, JPEG XL). Sources carrying "
                 "a mastering peak are unaffected")
      ->check(CLI::PositiveNumber)
      ->group("HDR & Color");
  std::map<std::string, HighDpiMode> hdpi_map{
      {"auto", HighDpiMode::Auto}, {"yes", HighDpiMode::Yes}, {"no", HighDpiMode::No}};
  app.add_option("--high-dpi", args.high_dpi_mode, "High-DPI mode (default: auto)")
      ->transform(CLI::CheckedTransformer(hdpi_map, CLI::ignore_case))
      ->option_text("{auto,yes,no}")
      ->default_str("auto")
      ->group("Comparison & Display");
  std::map<std::string, ScaleMethod> sm_map{
      {"nearest", ScaleMethod::Nearest},        {"bilinear", ScaleMethod::Bilinear},
      {"bicubic", ScaleMethod::Bicubic},        {"lanczos", ScaleMethod::Lanczos},
      {"ewa_lanczos", ScaleMethod::EWALanczos}, {"ewa_lanczossharp", ScaleMethod::EWALanczosSharp},
      {"mitchell", ScaleMethod::Mitchell},      {"catmull_rom", ScaleMethod::CatmullRom},
      {"spline36", ScaleMethod::Spline36},      {"spline64", ScaleMethod::Spline64},
  };
  std::string sm_option_text =
      "{nearest,bilinear,bicubic,lanczos,ewa_lanczos,ewa_lanczossharp,mitchell,catmull_rom,spline36,spline64}";
  app.add_option("--scale-method", args.scale_method,
                 "Picture scaling method for both up- and downscaling (default: nearest)")
      ->transform(CLI::CheckedTransformer(sm_map, CLI::ignore_case))
      ->option_text(sm_option_text)
      ->group("Scaling, Decoding & Playback");
  app.add_option("--plane-scale-method", args.plane_scale_method,
                 "Chroma plane interpolation method (default: lanczos)")
      ->transform(CLI::CheckedTransformer(sm_map, CLI::ignore_case))
      ->option_text(sm_option_text)
      ->group("Scaling, Decoding & Playback");

  app.add_option("--seek-to", args.seek_to, "Start playback at the specified time in seconds")
      ->group("Scaling, Decoding & Playback");
  app.add_option("--seek-to-frame", args.seek_to_frame, "Start playback from the Nth frame (0-based)")
      ->excludes("--seek-to")
      ->group("Scaling, Decoding & Playback");

  app.add_flag("--save-in-source", args.save_in_source,
               "Save frames (Ctrl+S / Ctrl+E) to the source video's directory instead of the current directory")
      ->group("Frame Export");
  app.add_option("--save-format", args.save_format, "Format of saved source frames (default: png)")
      ->group("Frame Export");
  app.add_option("--save-render-format", args.save_render_format, "Format of saved rendered frames (default: dpx)")
      ->group("Frame Export");

  std::map<std::string, LoggingLevel> ll_map{
      {"off", LoggingLevel::NONE},     {"critical", LoggingLevel::FATAL}, {"error", LoggingLevel::ERR},
      {"warning", LoggingLevel::WARN}, {"info", LoggingLevel::INFO},      {"debug", LoggingLevel::DEBUG},
      {"trace", LoggingLevel::TRACE},
  };
  auto *option_loglevel = app.add_option("--loglevel", args.log_level, "Log level (default: info)")
                              ->transform(CLI::CheckedTransformer(ll_map, CLI::ignore_case))
                              ->option_text("{off,critical,error,warning,info,debug,trace}")
                              ->group("Logging");
  app.add_flag("--debug", "Shorthand for --loglevel debug")->excludes(option_loglevel)->group("Logging");

  std::map<std::string, HardwareDecoder> hw_map{
      {"none", HardwareDecoder::None},
      {"auto", HardwareDecoder::Auto},
      {"videotoolbox", HardwareDecoder::VideoToolbox},
      {"vaapi", HardwareDecoder::VAAPI},
      {"cuda", HardwareDecoder::CUDA},
      {"d3d12va", HardwareDecoder::D3D12VA},
      {"d3d11va", HardwareDecoder::D3D11VA},
      {"dxva2", HardwareDecoder::DXVA2},
  };
  app.add_option("--hardware-decoder", args.hardware_decoder, "Hardware decoder (default: auto)")
      ->transform(CLI::CheckedTransformer(hw_map, CLI::ignore_case))
      ->option_text("{none,auto,videotoolbox,vaapi,cuda,d3d12va,d3d11va,dxva2}")
      ->group("Scaling, Decoding & Playback");

#ifdef EYEQ_ENABLE_DECKLINK
  app.add_flag("--monitor-status", args.monitor_status,
               "Print the read-only DeckLink device/mode catalog and exit; enables nothing")
      ->group("DeckLink Monitoring");
  app.add_option("--monitor-device", args.monitor_device,
                 "Enable DeckLink monitoring ('auto', index:<n>, or id:<persistent-id>). Requires "
                 "--target-display-nits")
      ->group("DeckLink Monitoring");
  app.add_option("--monitor-mode", args.monitor_mode,
                 "Monitor mode: 'auto' (nearest native mode to main video, default) or exact WxH@N / WxH@N/D "
                 "(e.g. 3840x2160@50 or 3840x2160@30000/1001)")
      ->group("DeckLink Monitoring");
  app.add_option("--monitor-connection", args.monitor_connection,
                 "Output connection: auto (device's active output, preferring SDI, default), sdi, or hdmi")
      ->group("DeckLink Monitoring");
  app.add_option("--monitor-pixel-format", args.monitor_pixel_format,
                 "Output pixel format: v210 or r210 (default: v210)")
      ->group("DeckLink Monitoring");
  app.add_option("--monitor-color", args.monitor_color_target,
                 "Color target: auto (follows --target-display-nits, default), sdr709 (BT.709/BT.1886), or "
                 "pq2020 (BT.2020/PQ)")
      ->group("DeckLink Monitoring");
#endif

  try {
    app.parse(argc, argv);
  } catch (const CLI::ParseError &e) {
    exit(app.exit(e));
  }

  if (app.count("--debug")) {
    args.log_level = LoggingLevel::DEBUG;
  }

  // There is no default mapping target: without --target-display-nits eyeq does
  // not map (system); with it the default mapping is spline.
  args.target_display_set = app.count("--target-display-nits") > 0;
  args.tone_mapping_set = app.count("--tone-mapping") > 0;
  if (args.target_display_set) {
    if (args.target_display_spec == "sdr") {
      args.target_kind = TargetKind::Sdr;
    } else {
      size_t pos = 0;
      try {
        args.target_display_nits = std::stod(args.target_display_spec, &pos);
      } catch (const std::exception &) {
        pos = 0;
      }
      if (pos == 0 || pos != args.target_display_spec.size()) {
        Logger->critical("--target-display-nits must be a number of nits or 'sdr', got '{}'", args.target_display_spec);
        exit(1);
      }
      args.target_kind = TargetKind::HdrNits;
    }
  }
  if (!args.tone_mapping_set) {
    args.tone_mapping = args.target_display_set ? ToneMapping::Spline : ToneMapping::System;
  }
  args.default_mastering_nits_set = app.count("--default-mastering-nits") > 0;
  args.reference_white_set = app.count("--reference-white") > 0;
  args.hardware_decoder_set = app.count("--hardware-decoder") > 0;

#ifdef EYEQ_ENABLE_DECKLINK
  if (!args.monitor_device.has_value() && args.monitor_mode.has_value()) {
    Logger->critical("--monitor-mode requires --monitor-device");
    exit(1);
  }
#endif

  int video_idx = 0;
  std::optional<int> ref_idx;
  std::optional<int> main_idx;
  for (auto *option : app.parse_order()) {
    if (option == option_videos)
      video_idx++;
    if (option == option_main)
      main_idx = video_idx;
    if (option == option_ref)
      ref_idx = video_idx;
  }

  video_idx = 0;
  std::optional<int> main_id;
  for (const auto &video : videos) {
    const bool is_ref = ref_idx.value_or(-1) == video_idx;
    const bool is_main = main_idx.value_or(-1) == video_idx;

    if (is_main)
      main_id = video_idx;
    if (is_ref)
      args.ref_id = video_idx;

    // Split video path and per-video filter
    std::string path = video;
    std::string filter;
    size_t sep_pos = video.rfind(args.filter_sep);
    if (sep_pos != std::string::npos) {
      path = video.substr(0, sep_pos);
      filter = video.substr(sep_pos + args.filter_sep.size());
    } else {
      filter = args.default_filter;
    }
    args.videos.push_back(path);
    args.filters.push_back(filter);
    video_idx++;
  }

  args.main_id = main_idx.has_value() ? main_id.value() : (args.ref_id.has_value() ? args.ref_id.value() : 0);

  // Number of non-reference videos
  size_t nb_display_videos = args.videos.size() - (args.ref_id.has_value() ? 1 : 0);

  // Set and validate display mode
  if (!display_mode.has_value()) {
    if (nb_display_videos == 2) {
      display_mode = DisplayMode::Slide;
    } else {
      display_mode = DisplayMode::Fill;
    }
  }
  args.display_mode = display_mode.value();

  if (DisplayMode::Slide == args.display_mode) {
    if (nb_display_videos < 2) {
      Logger->critical("At least 2 videos are needed for slide mode");
      exit(1);
    } else if (nb_display_videos > 2) {
      Logger->warn("{} videos are given, only the first 2 will be used", nb_display_videos);
    }
  } else if (DisplayMode::Grid == args.display_mode) {
    if (nb_display_videos < 2) {
      Logger->critical("At least 2 videos are needed for grid mode");
      exit(1);
    }
  }

  if (args.grid_w > 0 && args.grid_h > 0) {
    if (args.grid_w * args.grid_h < static_cast<int>(nb_display_videos)) {
      Logger->critical("The numbers of columns and rows in grid mode must be larger than the number of videos");
      exit(1);
    }
  }
}

static void update_window_and_grid_size(int &win_w, int &win_h, int &grid_w, int &grid_h, const int video_w,
                                        const int video_h, const int nb_videos, SDL_DisplayID display_id,
                                        bool high_dpi) {
  int display_w, display_h;
  Window::GetDisplayResolution(display_w, display_h, display_id, high_dpi);
  float pixel_density = Window::GetDisplayPixelDensity(display_id, high_dpi);

  bool win_auto = win_w <= 0 || win_h <= 0;
  bool grid_auto = grid_w <= 0 || grid_h <= 0;
  if (grid_auto) {
    int max_w = win_auto ? display_w : win_w;
    int max_h = win_auto ? display_h : win_h;
    calculate_best_grid_size(grid_w, grid_h, max_w, max_h, pixel_density, video_w, video_h, nb_videos);
    Logger->debug("Best grid size is {}x{}", grid_w, grid_h);
  }

  if (win_auto) {
    calculate_best_window_size(grid_w, grid_h, win_w, win_h, display_w, display_h, pixel_density, video_w, video_h);
    Logger->debug("Best window size is {}x{}", win_w, win_h);
  }
}

// Fit the initial comparison geometry to the fixed canvas. The canvas does not
// depend on the window size, so this runs once at startup; a window resize only
// changes the preview rectangle and never re-runs the source mapping.
static void fit_to_canvas(DisplayState &state, int canvas_w, int canvas_h, int src_w, int src_h,
                          DisplayMode display_mode) {
  if (DisplayMode::Grid != display_mode) {
    int resized_w, resized_h;
    Window::FitResolutionWithAspectRatio(resized_w, resized_h, (float)src_w / src_h, canvas_w, canvas_h);
    state.scale = static_cast<float>(resized_w) / src_w;
    state.offset_x = ((static_cast<float>(canvas_w) - resized_w) / 2.);
    state.offset_y = ((static_cast<float>(canvas_h) - resized_h) / 2.);
  } else {
    // In Grid mode, state.scale is a relative zoom factor; initial 1.0 means fit to cell.
    state.scale = 1.;
    state.offset_x = 0.;
    state.offset_y = 0.;
  }
}

static void sigterm_handler([[maybe_unused]] int sig) { exit(123); }

// Saves the frames the user is currently seeing. The serial in the file name
// comes from the consumed snapshot, not from the mutating decode cursor, so the
// saved file matches the displayed frame even if the player has moved on.
static void save_snapshot_frames(const EyeQArgs &args, const FrameSnapshot &snapshot) {
  for (const auto &[id, frame] : snapshot.frames) {
    int serial = 0;
    if (auto it = snapshot.metadata.find(id); it != snapshot.metadata.end()) {
      serial = it->second.frame_serial;
    }
    std::filesystem::path filename(args.videos[id]);
    std::filesystem::path path;
    if (args.save_in_source) {
      path = filename.parent_path();
    }
    path /= fmt::format("{:04d}.{}.{}.{}", serial, id, filename.filename().string(), args.save_format);
    if (save_frame(frame.get(), path.string(), args.save_format) < 0) {
      Logger->error("Failed to save frame to {}", path.string());
    } else {
      Logger->info("{} saved", path.string());
    }
  }
}

#ifdef EYEQ_ENABLE_DECKLINK

static const char *ConnectionName(VideoConnection connection) {
  return connection == VideoConnection::HDMI ? "hdmi" : "sdi";
}

static const char *PixelFormatName(PixelFormat format) { return format == PixelFormat::R210 ? "r210" : "v210"; }

static const char *KnownBool(bool known, bool value) { return !known ? "unknown" : (value ? "yes" : "no"); }

// A stable, unambiguous label for logs: index, persistent id and display name.
static std::string FormatDeviceLabel(const DeviceInfo &device) {
  std::string label = fmt::format("index:{}", device.index);
  if (device.has_persistent_id) {
    label += fmt::format(" id:{}", device.id.persistent_id);
  }
  const std::string &name = !device.display_name.empty() ? device.display_name : device.model_name;
  if (!name.empty()) {
    label += fmt::format(" \"{}\"", name);
  }
  return label;
}

static std::string FormatConnections(const MonitorConnections &connections) {
  if (!connections.known) {
    return "unknown (device did not report them)";
  }
  std::string text;
  if (connections.sdi) {
    text = "sdi";
  }
  if (connections.hdmi) {
    if (!text.empty()) {
      text += ",";
    }
    text += "hdmi";
  }
  return text.empty() ? "none" : text;
}

static const DeviceInfo *FindCatalogDevice(const DeviceCatalog &catalog, const DeviceId &selector) {
  if (!selector.persistent_id.empty()) {
    for (const DeviceInfo &device : catalog.devices) {
      if (device.has_persistent_id && device.id.persistent_id == selector.persistent_id) {
        return &device;
      }
    }
    return nullptr;
  }
  for (const DeviceInfo &device : catalog.devices) {
    if (device.index == selector.index) {
      return &device;
    }
  }
  return nullptr;
}

// --monitor-status: read-only device/mode catalog, printed and exited before any
// SDL/GPU/player work. Throws on a hard enumeration failure.
static void PrintMonitorStatus() {
  const DeviceCatalog catalog = DeckLinkOutput::Enumerate();
  if (catalog.status != DeviceCatalog::Status::Ok) {
    throw std::runtime_error("DeckLink enumeration failed: " + catalog.error);
  }
  std::printf("DeckLink API version: %s\n", catalog.api_version.empty() ? "(unknown)" : catalog.api_version.c_str());
  std::printf("Devices: %zu\n", catalog.devices.size());
  for (const DeviceInfo &device : catalog.devices) {
    std::printf("  %s\n", FormatDeviceLabel(device).c_str());
    std::printf("    playback=%s capture=%s active=%s\n",
                KnownBool(device.supports_playback_known, device.supports_playback),
                KnownBool(device.supports_capture_known, device.supports_capture),
                KnownBool(device.active_known, device.active));
    std::printf("    output connections: %s\n", FormatConnections(device.connections).c_str());
    if (device.supports_playback_known && !device.supports_playback) {
      std::printf("    modes: (device does not support playback)\n");
      continue;
    }
    for (const VideoConnection connection : {VideoConnection::SDI, VideoConnection::HDMI}) {
      for (const PixelFormat format : {PixelFormat::V210, PixelFormat::R210}) {
        std::vector<MonitorMode> modes;
        std::string error;
        if (!DeckLinkOutput::ListModes(device.id, connection, format, &modes, &error)) {
          std::printf("    %s/%s: (query failed: %s)\n", ConnectionName(connection), PixelFormatName(format),
                      error.c_str());
          continue;
        }
        if (modes.empty()) {
          continue;
        }
        std::string line;
        for (const MonitorMode &mode : modes) {
          if (!line.empty()) {
            line += " ";
          }
          line += FormatMonitorMode(mode);
        }
        std::printf("    %s/%s: %s\n", ConnectionName(connection), PixelFormatName(format), line.c_str());
      }
    }
  }
}

// Resolves and opens the monitoring output strictly before anything is enabled.
// Every parse/validation/catalog/open failure throws with a message: an
// unsupported request is rejected, never silently downgraded to SDR, and no
// device configuration is written (the catalog query and Open only read).
//
// `auto` device/connection/mode/color are explicit, logged choices. A device
// candidate is only abandoned when opening it fails (e.g. busy) and another
// playback-capable device exists; a single explicit selector always surfaces the
// real error. The aggregate of every candidate's failure is reported, never a
// silent fallback.
static std::unique_ptr<MonitorOutput> SetupMonitor(RenderContext &context, DisplayCoordinator &coordinator,
                                                   const EyeQArgs &args, int source_width, int source_height,
                                                   double source_fps) {
  std::string error;

  PixelFormat pixel_format = PixelFormat::V210;
  if (!ParseMonitorPixelFormat(args.monitor_pixel_format, &pixel_format, &error)) {
    throw std::runtime_error("--monitor-pixel-format: " + error);
  }
  MonitorConnectionChoice connection_choice;
  if (!ParseMonitorConnectionChoice(args.monitor_connection, &connection_choice, &error)) {
    throw std::runtime_error("--monitor-connection: " + error);
  }
  MonitorColorTarget color_requested;
  if (!ParseMonitorColorTarget(args.monitor_color_target, &color_requested, &error)) {
    throw std::runtime_error("--monitor-color: " + error);
  }
  bool mode_auto = true;
  MonitorMode requested;
  if (args.monitor_mode.has_value() && !ParseMonitorModeChoice(*args.monitor_mode, &mode_auto, &requested, &error)) {
    throw std::runtime_error("--monitor-mode: " + error);
  }

  // The mapping target decides the wire: a peak in nits is pq2020, sdr is sdr709.
  // An explicit --monitor-color must agree with it (a monitor peak is never
  // guessed, and a SDR wire has no HDR peak).
  const bool target_is_hdr = args.target_kind == TargetKind::HdrNits;
  // A SDR monitor target peaks at the SDR reference white.
  const double monitor_peak = target_is_hdr ? args.target_display_nits : args.reference_white;
  MonitorColorTarget color_target;
  std::string color_reason;
  ResolveMonitorColorTarget(color_requested, target_is_hdr, &color_target, &color_reason);
  if ((color_target == MonitorColorTarget::PqBt2020) != target_is_hdr) {
    throw std::runtime_error(fmt::format("--monitor-color {} contradicts --target-display-nits {}: pq2020 needs a "
                                         "peak in nits, sdr709 needs 'sdr'",
                                         MonitorColorTargetLabel(color_target), args.target_display_spec));
  }

  const DeviceCatalog catalog = DeckLinkOutput::Enumerate();
  if (catalog.status != DeviceCatalog::Status::Ok) {
    throw std::runtime_error("failed to enumerate DeckLink devices: " + catalog.error);
  }

  // Ordered candidates: 'auto' is every playback-capable device in enumeration
  // order; an explicit selector is exactly one candidate resolved against the
  // catalog so its connection mask is available exactly as for auto.
  std::vector<DeviceInfo> candidates;
  if (args.monitor_device.has_value() && *args.monitor_device != "auto") {
    DeviceId selector;
    if (!ParseDeviceSelector(*args.monitor_device, &selector, &error)) {
      throw std::runtime_error("--monitor-device: " + error);
    }
    const DeviceInfo *found = FindCatalogDevice(catalog, selector);
    if (found == nullptr) {
      throw std::runtime_error("--monitor-device: device not found: " + *args.monitor_device);
    }
    candidates.push_back(*found);
  } else {
    for (const DeviceInfo &device : catalog.devices) {
      if (device.supports_playback_known && device.supports_playback) {
        candidates.push_back(device);
      }
    }
    if (candidates.empty()) {
      throw std::runtime_error("--monitor-device auto: no playback-capable DeckLink device found");
    }
  }

  std::string aggregate;
  for (const DeviceInfo &device : candidates) {
    std::string device_error;
    try {
      VideoConnection connection = VideoConnection::SDI;
      std::string connection_reason;
      if (!ResolveMonitorConnection(connection_choice, device.connections, &connection, &connection_reason,
                                    &device_error)) {
        throw std::runtime_error("--monitor-connection: " + device_error);
      }

      // The mode must come from the device's native list; nothing is constructed
      // that ListModes did not return.
      std::vector<MonitorMode> modes;
      if (!DeckLinkOutput::ListModes(device.id, connection, pixel_format, &modes, &device_error)) {
        throw std::runtime_error("failed to query DeckLink native modes: " + device_error);
      }
      MonitorMode selected;
      std::string mode_reason;
      if (mode_auto) {
        if (!SelectMonitorModeForSource(modes, source_width, source_height, source_fps, &selected, &mode_reason,
                                        &device_error)) {
          throw std::runtime_error("--monitor-mode: " + device_error);
        }
      } else {
        if (!SelectMonitorMode(modes, requested, &selected, &device_error)) {
          throw std::runtime_error("--monitor-mode: " + device_error);
        }
        mode_reason = "explicit";
      }

      OutputRequest request;
      if (!BuildMonitorOutputRequest(device.id, selected, connection, pixel_format, color_target, monitor_peak,
                                     &request, &device_error)) {
        throw std::runtime_error("invalid monitor output request: " + device_error);
      }

      auto backend = std::make_unique<DeckLinkOutput>();
      ResolvedOutput resolved;
      if (!backend->Open(request, &resolved, &device_error)) {
        throw std::runtime_error("failed to open the DeckLink output: " + device_error);
      }
      Logger->info("Monitoring enabled: device {} mode {} ({}) connection {} ({}) pixel format {} color target {} "
                   "({}), monitor peak {:.1f} nits, reference white {:.1f} nits (paced playback in sync with the "
                   "desktop)",
                   FormatDeviceLabel(device), FormatMonitorMode(resolved.mode), mode_reason,
                   ConnectionName(resolved.connection), connection_reason, PixelFormatName(pixel_format),
                   MonitorColorTargetLabel(color_target), color_reason, monitor_peak, args.reference_white);
      return std::make_unique<MonitorOutput>(context, coordinator, std::move(backend), resolved);
    } catch (const std::exception &e) {
      if (candidates.size() == 1) {
        throw; // a single candidate surfaces its real error unchanged
      }
      if (!aggregate.empty()) {
        aggregate += "; ";
      }
      aggregate += FormatDeviceLabel(device) + ": " + e.what();
    }
  }
  throw std::runtime_error("no monitor device could be opened: " + aggregate);
}
#endif

int main(int argc, char **argv) {
#ifdef _WIN32
  SetConsoleCP(CP_UTF8);
  SetConsoleOutputCP(CP_UTF8);
#endif

  struct EyeQArgs args{
      .filter_sep = "@",
      .autorotate = true,
      .flicker_interval = 0,
      .win_w = 0,
      .win_h = 0,
      .grid_w = 0,
      .grid_h = 0,
      .full_screen = false,
      .high_dpi_mode = HighDpiMode::Auto,
      .scale_method = ScaleMethod::Nearest,
      .plane_scale_method = ScaleMethod::Lanczos,
      .seek_to = 0.,
      .seek_to_frame = 0,
      .save_in_source = false,
      .save_format = "png",
      .save_render_format = "dpx",
      .log_level = LoggingLevel::INFO,
      .hardware_decoder = HardwareDecoder::Auto,
      .reference_white = PL_COLOR_SDR_WHITE,
      .reference_white_set = false,
      .hdrvivid_render = false,
      .target_display_nits = 0.0,
      .target_display_set = false,
      .target_display_spec = "",
      .target_kind = TargetKind::None,
      .tone_mapping = ToneMapping::System,
      .tone_mapping_set = false,
      .default_mastering_nits = 0.0,
      .default_mastering_nits_set = false,
      .hardware_decoder_set = false,
  };

  parse_args(args, argc, argv);
  set_log_level(args.log_level);

#ifdef EYEQ_ENABLE_DECKLINK
  // A read-only catalog print; it enables nothing and exits before SDL/GPU work.
  if (args.monitor_status) {
    try {
      PrintMonitorStatus();
    } catch (const std::exception &e) {
      Logger->critical("{}", e.what());
      return 1;
    }
    return 0;
  }
#endif

  if (args.target_kind == TargetKind::HdrNits &&
      (args.target_display_nits <= 0.0 || args.target_display_nits > 10000.0)) {
    Logger->critical("--target-display-nits must be in the range (0, 10000] nits, or 'sdr'");
    return 1;
  }

  if (args.default_mastering_nits_set &&
      (args.default_mastering_nits <= 0.0 || args.default_mastering_nits > 10000.0)) {
    Logger->critical("--default-mastering-nits must be in the range (0, 10000] nits");
    return 1;
  }

  // The two questions are independent but not every pair is meaningful: mapping
  // needs a target, and "system" means eyeq has none. Every path where eyeq itself
  // must map to a known display is refused without a target instead of silently
  // mapping to a guessed one.
  {
    const bool system_mapping = args.tone_mapping == ToneMapping::System;
    std::string conflict;
    if (!args.target_display_set && !system_mapping) {
      conflict = fmt::format("--tone-mapping {} needs a mapping target: pass --target-display-nits <nits|sdr>",
                             ToString(args.tone_mapping));
    } else if (args.target_display_set && system_mapping) {
      conflict = "--tone-mapping system means eyeq does not map, so it cannot be combined with "
                 "--target-display-nits";
    } else if (args.hdrvivid_render && !args.target_display_set) {
      conflict = "--hdrvivid-render needs a target display luminance: pass --target-display-nits <nits|sdr>";
    }
#ifdef EYEQ_ENABLE_DECKLINK
    if (conflict.empty() && args.monitor_device.has_value() && !args.target_display_set) {
      conflict = "--monitor-device needs a mapping target: pass --target-display-nits <nits|sdr>";
    }
#endif
    if (!conflict.empty()) {
      Logger->critical("{}", conflict);
      return 1;
    }
  }

  signal(SIGINT, sigterm_handler);  // Interrupt (ANSI)
  signal(SIGTERM, sigterm_handler); // Termination (ANSI)

  uint32_t flags = SDL_INIT_VIDEO;
  if (!SDL_Init(flags)) {
    Logger->critical("Could not initialize SDL: {}", SDL_GetError());
    exit(1);
  }

  // Allow mouse clicks to pass through to inactive windows on macOS, so that
  // click events reach the SDL event loop even when the app is not activated.
  SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
  SDL_DisplayID display_id = Window::CurrentDisplay();

  SyncPlayer player;
  int num_videos = static_cast<int>(args.videos.size());
  int decode_threads = std::max(1, static_cast<int>(std::thread::hardware_concurrency()) / num_videos);
  std::vector<int> ids;
  for (int i = 0; i < num_videos; i++) {
    try {
      player.AddVideoSource(std::make_unique<VideoSource>(args.videos[i], args.filters[i], decode_threads,
                                                          args.hardware_decoder, args.autorotate),
                            i);
    } catch (const std::exception &e) {
      Logger->critical(e.what());
      return 1;
    }
    if (!args.ref_id.has_value() || i != args.ref_id.value())
      ids.push_back(i);
  }

  // Determine frame cache size: env override > auto based on total resolution
  {
    size_t frame_cache = 32;
    const char *env_cache = std::getenv("EYEQ_FRAME_CACHE");
    if (env_cache) {
      frame_cache = std::stoul(env_cache);
      Logger->info("Frame cache set to {} via EYEQ_FRAME_CACHE", frame_cache);
    } else {
      // Total resolution = sum of width * height across all videos
      int64_t total_pixels = 0;
      for (auto &[id, src] : player) {
        total_pixels += static_cast<int64_t>(src->CodecWidth()) * src->CodecHeight();
      }
      // 8K ~ 7680x4320 = 33,177,600 pixels;  16K ~ 2x 8K = 66,355,200 pixels
      constexpr int64_t k8KPixels = 33'177'600;
      constexpr int64_t k16KPixels = k8KPixels * 4;
      if (total_pixels > k16KPixels) {
        frame_cache = 8;
      } else if (total_pixels > k8KPixels) {
        frame_cache = 16;
      }
      Logger->debug("Total resolution {:.1f} Mpx, frame cache auto-set to {}", total_pixels / 1e6, frame_cache);
    }
    for (auto &[id, src] : player) {
      src->SetMaxCachedFrames(frame_cache);
    }
  }
  player.SetMainId(args.main_id);
  Logger->info("Main video is #{}: {}", args.main_id, args.videos[args.main_id]);
  try {
    player.StartSources(args.seek_to, args.seek_to_frame);
  } catch (const std::exception &e) {
    Logger->critical("Failed to start sources: {}", e.what());
    player.Stop();
    SDL_Quit();
    return 1;
  }

  // The stream line printed by AddVideoSource() describes the decoder input; the
  // per-video filter (e.g. setparams) and the renderer's reading of the frame
  // are only known once frames are decoded.
  for (auto &[id, src] : player) {
    // The frame the renderer receives, after the filter graph (user filter,
    // display rotation). What matters to the user is reported by "rendered as".
    const std::string filter = src->EffectiveFilter();
    const std::string via = filter.empty() ? "" : fmt::format(", filter: {}", filter);
    const auto decoded = src->FilterChangeString();
    Logger->debug("Video #{} after filters: {} ({}){}", id, src->OutputFrameString(),
                  decoded ? "decoded: " + *decoded : std::string("unchanged"), via);
    // How the renderer reads that frame. Tags it ignores or overrides and the
    // defaults it fills in are applied silently by libplacebo, so they are INFO.
    std::shared_ptr<AVFrame> frame = src->CurrentFrame();
    Interpretation interpretation = DescribeInterpretation(frame.get());
    // A mapped Dolby Vision RPU overrides the matrix tag, so the guess is not part of what is rendered.
    if (const auto tag = src->MatrixGuessedFrom(); tag && !MapsDolbyVisionRpu(frame.get())) {
      const char *name = av_color_space_name(*tag);
      interpretation.text += fmt::format(" [matrix guessed from size, tag '{}']", name ? name : "invalid");
      interpretation.notable = true;
    }
    if (interpretation.notable) {
      Logger->info("Video #{} rendered as: {}", id, interpretation.text);
    } else {
      Logger->debug("Video #{} rendered as: {}", id, interpretation.text);
    }
  }

  // Check if hardware decoding took effect for all videos
  if (args.hardware_decoder != HardwareDecoder::None) {
    auto unused_ids = player.CheckUnusedHardwareDecoders();
    if (!unused_ids.empty()) {
      std::string codec_list;
      for (int id : unused_ids) {
        if (!codec_list.empty())
          codec_list += ", ";
        codec_list += fmt::format("#{} ({})", id, args.videos[id]);
      }
      static const std::map<HardwareDecoder, const char *> hw_names = {
          {HardwareDecoder::Auto, "auto"},       {HardwareDecoder::VideoToolbox, "videotoolbox"},
          {HardwareDecoder::VAAPI, "vaapi"},     {HardwareDecoder::CUDA, "cuda"},
          {HardwareDecoder::D3D12VA, "d3d12va"}, {HardwareDecoder::D3D11VA, "d3d11va"},
          {HardwareDecoder::DXVA2, "dxva2"},
      };
      auto it = hw_names.find(args.hardware_decoder);
      const char *hardware_decoder = (it != hw_names.end()) ? it->second : "unknown";
      // Only a decoder the user asked for is worth a warning; the default
      // `auto` silently falling back to software decoding is expected (DPX, PNG, ...)
      Logger->log(args.hardware_decoder_set ? spdlog::level::warn : spdlog::level::debug,
                  "Hardware decoder {} is requested but NOT USED for: {}. "
                  "These video streams may use unsupported codecs.",
                  hardware_decoder, codec_list);
    }
  }

  // Resolve high-dpi mode: auto → bool
  bool high_dpi;
  if (args.high_dpi_mode == HighDpiMode::Yes) {
    high_dpi = true;
  } else if (args.high_dpi_mode == HighDpiMode::No) {
    high_dpi = false;
  } else {
    // Auto: enable high-dpi if display has high pixel density and video exceeds logical display resolution
    float pixel_density = Window::GetDisplayPixelDensity(display_id, true);
    if (pixel_density > 1.0f) {
      int display_w, display_h;
      Window::GetDisplayResolution(display_w, display_h, display_id, false);
      high_dpi = player.Width() > display_w || player.Height() > display_h;
      if (high_dpi) {
        Logger->debug("Auto-enabling high-dpi mode: video {}x{} exceeds display {}x{} (pixel density: {:.1f})",
                      player.Width(), player.Height(), display_w, display_h, pixel_density);
      }
    } else {
      high_dpi = false;
    }
  }

  std::string title = generate_title(args, ids);
  if (DisplayMode::Grid == args.display_mode) {
    update_window_and_grid_size(args.win_w, args.win_h, args.grid_w, args.grid_h, player.Width(), player.Height(),
                                ids.size(), display_id, high_dpi);
  } else {
    if (args.win_w <= 0 || args.win_h <= 0) {
      args.win_w = player.Width();
      args.win_h = player.Height();
    }
  }
  Window window(title, args.win_w, args.win_h, args.log_level, high_dpi, display_id, args.full_screen);

  // The fixed comparison canvas is independent of the window: the source video
  // size for Fill/Slide and the grid layout size for Grid.
  const int canvas_w = (DisplayMode::Grid == args.display_mode) ? window.PixelWidth() : player.Width();
  const int canvas_h = (DisplayMode::Grid == args.display_mode) ? window.PixelHeight() : player.Height();

  // Monitoring (SDK-enabled builds) makes the external monitor the comparison
  // target; the desktop window is then a preview.
  bool monitoring = false;
#ifdef EYEQ_ENABLE_DECKLINK
  monitoring = args.monitor_device.has_value();
#endif

  // Without a mapping target eyeq does not map, so the output follows the main
  // video and the system maps it. That only works when the output can carry every
  // source: a SDR output (SDR main video) cannot carry a HDR source, and nothing
  // would map it. Refuse instead of clipping silently.
  if (args.target_kind == TargetKind::None) {
    bool any_hdr = false;
    for (int id = 0; id < static_cast<int>(args.videos.size()); ++id) {
      any_hdr = any_hdr || player.GetVideoSource(id)->IsHdr();
    }
    const bool main_is_hdr = player.GetVideoSource(args.main_id)->IsHdr();
    std::string conflict;
    if (any_hdr && !main_is_hdr) {
      conflict = "the main video is SDR but there is a HDR video: pass --target-display-nits sdr to map it "
                 "to SDR, or --target-display-nits <nits> for a HDR output";
    }
    if (!conflict.empty()) {
      Logger->critical("{}", conflict);
      window.Shutdown();
      SDL_Quit();
      return 1;
    }
  }

  DisplayCoordinator::Config coordinator_config;
  coordinator_config.mode = args.display_mode;
  coordinator_config.scale_method = args.scale_method;
  coordinator_config.plane_scale_method = args.plane_scale_method;
  coordinator_config.pixel_density = window.GetDisplayPixelDensity();
  coordinator_config.enable_osd = true;
  coordinator_config.target_kind = args.target_kind;
  coordinator_config.tone_mapping = args.tone_mapping;
  coordinator_config.monitoring = monitoring;
  coordinator_config.work_precision = WorkPrecision::F16;
  coordinator_config.hdrvivid = args.hdrvivid_render;
  // Initial value only: the renderer adopts the output primaries on the first
  // feed (BT.709 for a SDR target, BT.2020 for a target in nits, the main
  // video's without a target).
  coordinator_config.mapping_target.primaries =
      args.target_kind == TargetKind::Sdr ? PL_COLOR_PRIM_BT_709 : PL_COLOR_PRIM_BT_2020;
  const float reference_white = static_cast<float>(args.reference_white);
  // The reference white only affects a pipeline where SDR and HDR meet: as the
  // source SDR white when the main video is HDR (SetSdrWhiteOnHdr below) and as
  // the monitor mapping/wire SDR white when monitoring. A pure SDR desktop keeps
  // the libplacebo default and is unaffected.
  const float mapping_sdr_white = monitoring ? reference_white : PL_COLOR_SDR_WHITE;
  // A SDR target maps to the SDR white. Without a target the peak is resolved
  // from the sources on the first feed; the SDR white is only the initial value
  // (and the final one when every source is SDR).
  coordinator_config.mapping_target.peak_nits =
      args.target_kind == TargetKind::HdrNits ? static_cast<float>(args.target_display_nits) : mapping_sdr_white;
  coordinator_config.mapping_target.black_nits = 0.0f;
  coordinator_config.mapping_target.sdr_white_nits = mapping_sdr_white;
  coordinator_config.canvas_w = canvas_w;
  coordinator_config.canvas_h = canvas_h;
  auto coordinator = std::make_unique<DisplayCoordinator>(
      window.context(), coordinator_config,
      [&window](const struct pl_color_space *csp) { window.PresenterColorspaceHint(csp); });
  window.SetCoordinator(coordinator.get());
  if (args.default_mastering_nits_set) {
    coordinator->SetDefaultMasteringNits(args.default_mastering_nits);
  }

  if (args.reference_white_set) {
    coordinator->SetSdrWhiteOnHdr(reference_white);
  }
  coordinator->SetMainSource(args.main_id);

#ifdef EYEQ_ENABLE_DECKLINK
  std::unique_ptr<MonitorOutput> monitor;
  if (monitoring) {
    // The external monitor target is the same --target-display-nits peak used in
    // every other mode (applied through the coordinator's mapping target above).
    try {
      monitor = SetupMonitor(window.context(), *coordinator, args, player.Width(), player.Height(), player.FrameRate());
    } catch (const std::exception &e) {
      // No output was enabled; release the GPU resources before SDL_Quit so the
      // failure path follows the same ordering rule as the normal exit path.
      Logger->critical("Monitor output setup failed: {}", e.what());
      monitor.reset();
      coordinator.reset();
      window.Shutdown();
      SDL_Quit();
      return 1;
    }
  }
#endif
  // Maps a logical mouse position to canvas pixels through the fixed-canvas
  // preview rectangle. SDL reports mouse coordinates in logical pixels while the
  // layout is in device pixels, so the density is applied first.
  auto window_to_canvas = [&](float win_x, float win_y, float *cx, float *cy) -> bool {
    const float density = window.GetDisplayPixelDensity();
    const CanvasLayout layout = coordinator->canvas_layout(window.PixelWidth(), window.PixelHeight());
    return WindowToCanvas(layout, win_x * density, win_y * density, cx, cy);
  };

  struct DisplayState state = {
      .show_ref = false,
      .ids = ids,
      .amplify = args.amplify,
      .window_attached = true,
      .scale = 1.,
      .offset_x = 0.,
      .offset_y = 0.,
      .fill =
          {
              .id = ids[0],
          },
      .slide =
          {
              .split_pos = 0.5,
          },
      .grid =
          {
              .cols = args.grid_w,
              .rows = args.grid_h,
          },
  };
  if (args.ref_id.has_value()) {
    state.ref_id = args.ref_id.value();
  }
  if (DisplayMode::Slide == args.display_mode) {
    state.slide.left_id = ids[0];
    state.slide.right_id = ids[1];
  }

  // Fit the initial comparison geometry to the fixed canvas. Window resizes only
  // change the preview rectangle afterwards.
  fit_to_canvas(state, canvas_w, canvas_h, player.Width(), player.Height(), args.display_mode);

  std::atomic<bool> need_refresh = false;
  float seek_offset_s = 0.0;

  // Digit key modifier state for single-video operations
  struct DigitKeyState {
    bool held = false;
    bool used_as_modifier = false;
  } digit_keys[10];

  // Returns all held digit keys that have valid video sources
  auto get_held_digits = [&digit_keys, &player]() -> std::vector<int> {
    std::vector<int> held_ids;
    for (int i = 0; i < 10; i++) {
      if (digit_keys[i].held && player.HasVideoSource(i)) {
        held_ids.push_back(i);
      }
    }
    return held_ids;
  };
  std::string title_;
  // The snapshot currently fed to the renderers; Ctrl+S / Ctrl+E use its serials
  // so they match what the user sees. Owned by this (UI) thread.
  std::shared_ptr<const FrameSnapshot> shown_snapshot;
  // Set when the player reports an unrecoverable failure; the main loop then
  // leaves through the normal cleanup path with a non-zero exit code.
  bool fatal_exit = false;
  int exit_code = 0;
  std::string fatal_message;
  // When a rendered-frame save is pending, the next render must consume the
  // save request against the frames the user is looking at. Set on Ctrl+E and
  // cleared after that render, so no new snapshot is fed in between.
  bool hold_snapshot_for_save = false;

  // Player-thread notifications consumed by the UI thread. No callback mutates
  // DisplayState/title from the decode side.
  auto consume_player_events = [&]() {
    for (auto &outcome : player.TakeControlOutcomes()) {
      const char *status = "unknown";
      switch (outcome.status) {
      case ControlStatus::Ok:
        status = "ok";
        break;
      case ControlStatus::Boundary:
        status = "boundary";
        break;
      case ControlStatus::Failed:
        status = "failed";
        break;
      case ControlStatus::Cancelled:
        status = "cancelled";
        break;
      case ControlStatus::Rejected:
        status = "rejected";
        break;
      }
      if (outcome.status == ControlStatus::Failed || outcome.status == ControlStatus::Rejected) {
        Logger->error("Control request {} {}: {}", outcome.request_id, status, outcome.message);
      } else {
        Logger->debug("Control request {} {}: {}", outcome.request_id, status, outcome.message);
      }
      // A failed format fallback leaves the renderer without a usable mapping;
      // stop instead of continuing to feed frames the renderer rejected.
      if (outcome.kind == ControlKind::RequestFormatFallback && outcome.status == ControlStatus::Failed) {
        Logger->critical("Texture format fallback failed: {}", outcome.message);
        fatal_exit = true;
        exit_code = 1;
      }
    }
    if (player.ConsumeFatalError(&fatal_message)) {
      Logger->critical("Player stopped after an unrecoverable error: {}", fatal_message);
      fatal_exit = true;
      exit_code = 1;
    }
    if (uint32_t flickers = player.ConsumeFlickerEvents(); flickers > 0) {
      if (flickers % 2 == 1) {
        state.show_ref = !state.show_ref;
      }
      need_refresh = true;
    }
    if (player.ConsumeResolutionChanged()) {
      SDL_Event resize_event;
      resize_event.type = SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED;
      SDL_PushEvent(&resize_event);
    }
  };

  player.SetFlickerInterval(args.flicker_interval);

  player.Start(true);

#ifdef EYEQ_ENABLE_DECKLINK
  // One bounded output step per event-loop turn, so continuous UI events (which
  // skip the idle inner loop) cannot starve the monitor pump. The player's play
  // state drives the monitor's paced playback mode; a paused/stopped player keeps
  // the still path.
  auto pump_output = [&]() {
    if (monitor) {
      monitor->SetPlayback(player.State() == SyncPlayer::PlayState::kPlaying);
      monitor->Tick();
    }
  };
#else
  auto pump_output = []() {};
#endif

  // After all initialization, process accumulated system events and re-activate the window
  // Fix macOS issue where the window loses focus after lengthy initialization
  SDL_PumpEvents();
  window.Raise();
  EYEQ::ActivateApp();

  SDL_Event event;
  SDL_Keymod keymod;
  while (true) {
    SDL_PumpEvents();
    pump_output();
    while (!SDL_PeepEvents(&event, 1, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST)) {
      std::this_thread::sleep_for(std::chrono::milliseconds(kUpdateIntervalMS));

      consume_player_events();
      if (fatal_exit) {
        goto exit;
      }

      // Feed the newest publication (coalesced single slot) and derive title/OSD
      // from the same snapshot, so no cursor is queried after the frames arrived.
      // While a save is pending, skip feeding so Render() saves exactly the
      // frames named by the user's Ctrl+E.
      if (!hold_snapshot_for_save) {
        if (auto snapshot = player.TakeSnapshot()) {
          std::vector<int> failed_ids;
          try {
            failed_ids = coordinator->FeedFrames(snapshot->frames);
          } catch (const std::runtime_error &e) {
            Logger->critical("{}", e.what());
            exit_code = 1;
            goto exit;
          }
          if (!failed_ids.empty()) {
            // The fallback runs through the player's control path (rebuild filter
            // graph + re-seek); a failure is reported as a control outcome.
            for (int id : failed_ids) {
              Logger->warn("Video #{} ({}): texture format incompatible, requesting fallback", id, args.videos[id]);
            }
            player.RequestFormatFallback(failed_ids);
          } else {
            shown_snapshot = snapshot;
            std::string suffix = " ";
            if (DisplayMode::Fill == args.display_mode) {
              if (auto it = snapshot->metadata.find(state.fill.id); it != snapshot->metadata.end()) {
                suffix += it->second.pict_type;
              }
            }
            if (auto main_it = snapshot->metadata.find(args.main_id); main_it != snapshot->metadata.end()) {
              title_ = title + " @ No." + std::to_string(main_it->second.frame_serial) + " frame" + suffix;
            }
            state.osd_infos.clear();
            for (const auto &[id, info] : snapshot->metadata) {
              OsdInfo osd;
              osd.filename = std::filesystem::path(args.videos[id]).filename().string();
              osd.video_id = id;
              osd.pict_type = info.pict_type;
              osd.current_time_s = snapshot->current_time_s;
              osd.frame_serial = info.frame_serial;
              osd.total_frames = info.total_frames;
              state.osd_infos[id] = osd;
            }
            float duration = snapshot->end_time_s - snapshot->start_time_s;
            state.total_duration_s = duration;
            if (duration > 0) {
              state.playback_progress = (snapshot->current_time_s - snapshot->start_time_s) / duration;
              state.playback_progress = std::clamp(state.playback_progress, 0.0f, 1.0f);
            }
            state.playback_fps = snapshot->playback_fps;
            state.main_fps = snapshot->main_fps;
            need_refresh = true;
          }
        }
      }

      if (need_refresh) {
        // Recomposition is always safe: MonitorOutput::Submit() encodes the common
        // result into its own target before returning, so a later recomposition may
        // overwrite the borrowed texture (invariant 1, queue_order_gpu test).
        // Update time corresponding to mouse position (for OSD bottom-right display)
        if (state.show_osd && state.total_duration_s > 0) {
          float mx, my;
          SDL_GetMouseState(&mx, &my);
          float cx = 0.0f, cy = 0.0f;
          window_to_canvas(mx, my, &cx, &cy);
          float progress = cx / static_cast<float>(coordinator->canvas_width());
          progress = std::clamp(progress, 0.0f, 1.0f);
          state.mouse_time_s = progress * state.total_duration_s;
        } else {
          state.mouse_time_s = -1.0f;
        }
        try {
          window.Render(state);
        } catch (const std::runtime_error &e) {
          // e.g. a HDR output was requested but the platform offers no HDR surface
          Logger->critical("{}", e.what());
          exit_code = 1;
          goto exit;
        }
        hold_snapshot_for_save = false; // the pending rendered-frame save was consumed
        window.SetTitle(title_);
        need_refresh = false;
      }
      pump_output();
      SDL_PumpEvents();
    }

    keymod = SDL_GetModState();
    switch (event.type) {
    case SDL_EVENT_KEY_DOWN:
      if (SDLK_0 <= event.key.key && event.key.key <= SDLK_9) {
        int id = event.key.key - SDLK_0;
        if (!event.key.repeat) {
          Logger->debug("{} key pressed, marking as held", id);
          digit_keys[id].held = true;
          digit_keys[id].used_as_modifier = false;
        }
        break; // Do NOT switch video on KEY_DOWN; handled on KEY_UP
      }
      switch (event.key.key) {
      case SDLK_R:
        if (!state.ref_id.has_value()) {
          continue;
        }
        if (state.show_ref) {
          continue;
        }
        Logger->debug("r key pressed, display ref video");
        state.show_ref = true;
        need_refresh = true;
        break;
      case SDLK_S:
        if (keymod & SDL_KMOD_CTRL) {
          Logger->debug("ctrl+s key pressed, save frames");
          if (shown_snapshot) {
            save_snapshot_frames(args, *shown_snapshot);
          } else {
            Logger->warn("ctrl+s ignored: no displayed frame yet");
          }
        }
        break;
      case SDLK_E:
        if (keymod & SDL_KMOD_CTRL) {
          Logger->debug("ctrl+e key pressed, save rendered frame");
          const int id = args.main_id;
          std::filesystem::path path;
          std::filesystem::path src(args.videos[id]);
          if (args.save_in_source) {
            path = src.parent_path();
          }
          int serial = 0;
          if (shown_snapshot) {
            if (auto it = shown_snapshot->metadata.find(id); it != shown_snapshot->metadata.end()) {
              serial = it->second.frame_serial;
            }
          }
          path /= fmt::format("render_{:04d}.{}.{}.{}", serial, id, src.filename().string(), args.save_render_format);
          window.RequestSaveRenderedFrame(path);
          // Freeze snapshot feeding until the next Render() consumes the save
          // request, so the saved bytes are the frames named above.
          hold_snapshot_for_save = true;
          need_refresh = true; // force one render pass to consume the save request
        }
        break;
      case SDLK_T:
        if (DisplayMode::Slide == args.display_mode) {
          Logger->debug("t key pressed, swap the left and right videos");
          state.slide.left_id = ids[1];
          state.slide.right_id = ids[0];
          need_refresh = true;
        }
        break;
      }
      break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
      // Activate window on click if it doesn't have keyboard focus
      if (!window.HasInputFocus()) {
        EYEQ::ActivateApp();
        window.Raise();
      }
      break;
    case SDL_EVENT_MOUSE_MOTION:
      if (event.motion.state & SDL_BUTTON_MMASK) {
        // Convert the window-space delta into canvas pixels (the pan/zoom state
        // lives in canvas space).
        const float density = window.GetDisplayPixelDensity();
        const CanvasLayout layout = coordinator->canvas_layout(window.PixelWidth(), window.PixelHeight());
        const float sx = layout.preview.IsEmpty() ? 1.0f : layout.preview.w / static_cast<float>(layout.canvas_w);
        const float sy = layout.preview.IsEmpty() ? 1.0f : layout.preview.h / static_cast<float>(layout.canvas_h);
        state.offset_x += event.motion.xrel * density / sx;
        state.offset_y += event.motion.yrel * density / sy;
        state.offset_x = align_to_pixel_edge(state.offset_x, state.scale);
        state.offset_y = align_to_pixel_edge(state.offset_y, state.scale);
        state.window_attached = false;
        Logger->trace("offset x: {}, y: {}", state.offset_x, state.offset_y);
        need_refresh = true;
      } else if (DisplayMode::Slide == args.display_mode) {
        float cx = 0.0f, cy = 0.0f;
        window_to_canvas(event.motion.x, event.motion.y, &cx, &cy);
        float split_pos = align_to_pixel_edge(cx, state.scale) / static_cast<float>(coordinator->canvas_width());
        state.slide.split_pos = split_pos;
        Logger->trace("split_pos changed to {:.2f}", state.slide.split_pos);
        need_refresh = true;
      } else if (state.show_osd) {
        // Refresh OSD bottom-right time display on mouse move
        need_refresh = true;
      }
      break;
    case SDL_EVENT_MOUSE_WHEEL: {
      float new_scale, ratio_rel;
      if (SDL_MOUSEWHEEL_NORMAL == event.wheel.direction) {
        ratio_rel = event.wheel.y / 20.0;
      } else {
        ratio_rel = -event.wheel.y / 20.0;
      }
      new_scale = state.scale * (1 + ratio_rel);
      new_scale = FFMIN(FFMAX(new_scale, 0.01), 20.0 * window.GetDisplayPixelDensity());
      if (new_scale == state.scale) {
        break;
      }

      if (DisplayMode::Grid == args.display_mode) {
        float mouse_x, mouse_y;
        SDL_GetMouseState(&mouse_x, &mouse_y);
        window_to_canvas(mouse_x, mouse_y, &mouse_x, &mouse_y);

        // Calculate grid cell layout within the fixed canvas
        float line_width = kLineWidth * window.GetDisplayPixelDensity();
        float cell_width = (coordinator->canvas_width() - (state.grid.cols - 1) * line_width) / state.grid.cols;
        float cell_height = (coordinator->canvas_height() - (state.grid.rows - 1) * line_width) / state.grid.rows;

        // Determine which grid cell the mouse is in
        int col = 0, row = 0;
        float accum = 0;
        for (int c = 0; c < state.grid.cols; c++) {
          float next = accum + cell_width;
          if (mouse_x < next || c == state.grid.cols - 1) {
            col = c;
            break;
          }
          accum = next + line_width;
        }
        accum = 0;
        for (int r = 0; r < state.grid.rows; r++) {
          float next = accum + cell_height;
          if (mouse_y < next || r == state.grid.rows - 1) {
            row = r;
            break;
          }
          accum = next + line_width;
        }

        // Mouse position relative to the cell
        float mouse_in_cell_x = mouse_x - col * (cell_width + line_width);
        float mouse_in_cell_y = mouse_y - row * (cell_height + line_width);

        // Zoom centered on the mouse position within the cell
        state.offset_x = mouse_in_cell_x - (mouse_in_cell_x - state.offset_x) * new_scale / state.scale;
        state.offset_y = mouse_in_cell_y - (mouse_in_cell_y - state.offset_y) * new_scale / state.scale;
        state.scale = new_scale;
        state.offset_x = align_to_pixel_edge(state.offset_x, state.scale);
        state.offset_y = align_to_pixel_edge(state.offset_y, state.scale);
        state.window_attached = false;
        Logger->debug("grid scale changed to {:.2f}, cell ({}, {}), offset ({:.2f}, {:.2f})", state.scale, col, row,
                      state.offset_x, state.offset_y);
        need_refresh = true;
        break;
      }

      // Zoom centered on the mouse position
      float mouse_x, mouse_y;
      SDL_GetMouseState(&mouse_x, &mouse_y);
      window_to_canvas(mouse_x, mouse_y, &mouse_x, &mouse_y);
      state.offset_x = mouse_x - (mouse_x - state.offset_x) * new_scale / state.scale;
      state.offset_y = mouse_y - (mouse_y - state.offset_y) * new_scale / state.scale;
      state.scale = new_scale;
      state.offset_x = align_to_pixel_edge(state.offset_x, state.scale);
      state.offset_y = align_to_pixel_edge(state.offset_y, state.scale);
      state.slide.split_pos =
          align_to_pixel_edge(mouse_x, state.scale) / static_cast<float>(coordinator->canvas_width());
      state.window_attached = false;
      Logger->debug("scale changed to {:.2f}, mouse changed to ({:.2f}, {:.2f}), offset changed to ({:.2f}, {:.2f})",
                    state.scale, mouse_x, mouse_y, state.offset_x, state.offset_y);
      need_refresh = true;
    } break;
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
      Logger->debug("Window pixel size changed {}x{}", event.window.data1, event.window.data2);
      // A resize only recreates the swapchain and the preview rectangle. The
      // canvas is fixed, so the source mapping/HDR work is not re-run.
      need_refresh = window.OnResized();
      break;
    case SDL_EVENT_QUIT:
      goto exit;
    case SDL_EVENT_KEY_UP:
      if (event.key.key == SDLK_ESCAPE) {
        if (state.show_help) {
          Logger->debug("esc key released, close hotkey help");
          state.show_help = false;
          need_refresh = true;
          break;
        }
        // mpv-style: Esc leaves fullscreen first, a second press quits
        if (window.IsFullscreen()) {
          Logger->debug("esc key released, leave fullscreen");
          window.SetFullscreen(false);
          need_refresh = true;
          break;
        }
        goto exit;
      }
      if (event.key.key == SDLK_Q) {
        goto exit;
      }
      // Handle digit key release: switch video only if not used as modifier
      if (SDLK_0 <= event.key.key && event.key.key <= SDLK_9) {
        int id = event.key.key - SDLK_0;
        if (digit_keys[id].held && !digit_keys[id].used_as_modifier) {
          Logger->debug("{} key released (not modifier), switch to video {}", id, id);
          if (player.HasVideoSource(id)) {
            state.fill.id = id;
            need_refresh = true;
          } else {
            Logger->warn("{} is not a valid video ID", id);
          }
        }
        digit_keys[id].held = false;
        digit_keys[id].used_as_modifier = false;
        break;
      }
      switch (event.key.key) {
      case SDLK_A: {
        auto held = get_held_digits();
        if (!held.empty()) {
          for (int id : held) {
            Logger->debug("{} + A: step video {} to previous frame", id, id);
            digit_keys[id].used_as_modifier = true;
            player.StepPrevFrameSingle(id);
          }
        } else {
          Logger->debug("a key released, step to previous frame");
          player.StepPrevFrame();
        }
        break;
      }
      case SDLK_D: {
        auto held = get_held_digits();
        if (!held.empty()) {
          for (int id : held) {
            Logger->debug("{} + D: step video {} to next frame", id, id);
            digit_keys[id].used_as_modifier = true;
            player.StepNextFrameSingle(id);
          }
        } else {
          Logger->debug("d key released, step to next frame");
          player.StepNextFrame();
        }
        break;
      }
      case SDLK_R:
        if (!state.ref_id.has_value()) {
          break;
        }
        Logger->debug("r key released, hide ref video");
        state.show_ref = false;
        need_refresh = true;
        break;
      case SDLK_T:
        if (DisplayMode::Slide == args.display_mode) {
          Logger->debug("t key released, resumes the left and right videos back");
          state.slide.left_id = ids[0];
          state.slide.right_id = ids[1];
          need_refresh = true;
        }
        break;
      case SDLK_X:
        Logger->debug("x key released, force refresh");
        need_refresh = true;
        break;
      case SDLK_F:
        Logger->debug("f key released, toggle fullscreen");
        window.SetFullscreen(!window.IsFullscreen());
        need_refresh = true;
        break;
      case SDLK_Z:
        Logger->debug("z key released, fit to canvas");
        state.window_attached = true;
        fit_to_canvas(state, canvas_w, canvas_h, player.Width(), player.Height(), args.display_mode);
        need_refresh = true;
        break;
      case SDLK_SPACE:
        Logger->debug("space key pressed, switch pause state");
        player.InvertPause();
        break;
      case SDLK_F5: {
        auto held = get_held_digits();
        if (!held.empty()) {
          for (int id : held) {
            Logger->debug("{} + F5: reset offset for video {}", id, id);
            digit_keys[id].used_as_modifier = true;
            player.ResetVideoOffset(id);
          }
        } else {
          Logger->debug("F5: reset all video offsets");
          player.ResetAllVideoOffsets();
        }
        need_refresh = true;
        break;
      }
      case SDLK_I:
        Logger->debug("i key released, toggle OSD");
        state.show_osd = !state.show_osd;
        need_refresh = true;
        break;
      case SDLK_H:
        Logger->debug("h key released, toggle hotkey help");
        state.show_help = !state.show_help;
        need_refresh = true;
        break;
      case SDLK_SLASH:
        if (keymod & SDL_KMOD_SHIFT) {
          Logger->debug("? key released, toggle hotkey help");
          state.show_help = !state.show_help;
          need_refresh = true;
        }
        break;
      case SDLK_S:
        if (keymod & SDL_KMOD_SHIFT) {
          // Shift+S: seek to relative time at mouse X position
          if (!shown_snapshot) {
            break;
          }
          float mouse_x, mouse_y;
          SDL_GetMouseState(&mouse_x, &mouse_y);
          float progress = mouse_x / static_cast<float>(window.Width());
          float start = shown_snapshot->start_time_s;
          float end = shown_snapshot->end_time_s;
          float target = start + progress * (end - start);
          Logger->debug("Shift+S: seek to {:.2f}s (progress {:.2f})", target, progress);
          player.SeekTo(target);
        }
        break;
      case SDLK_HOME:
        seek_offset_s = -10000;
        goto do_seek;
      case SDLK_END:
        seek_offset_s = 10000;
        goto do_seek;
      case SDLK_PAGEUP:
        seek_offset_s = -60;
        goto do_seek;
      case SDLK_PAGEDOWN:
        seek_offset_s = 60;
        goto do_seek;
      case SDLK_LEFT:
        seek_offset_s = -1;
        goto do_seek;
      case SDLK_RIGHT:
        seek_offset_s = 1;
        goto do_seek;
      case SDLK_UP:
        seek_offset_s = -5;
        goto do_seek;
      case SDLK_DOWN:
        seek_offset_s = 5;
        goto do_seek;
      case SDLK_LEFTBRACKET:
        if (keymod & SDL_KMOD_SHIFT) {
          seek_offset_s = -10000;
        } else {
          seek_offset_s = -60;
        }
        goto do_seek;
      case SDLK_RIGHTBRACKET:
        if (keymod & SDL_KMOD_SHIFT) {
          seek_offset_s = 10000;
        } else {
          seek_offset_s = 60;
        }
      do_seek:
        {
          auto held = get_held_digits();
          if (!held.empty()) {
            for (int id : held) {
              Logger->debug("{} + seek: video {} seek offset {:.0f}s", id, id, seek_offset_s);
              digit_keys[id].used_as_modifier = true;
              player.SeekOffsetSingle(id, seek_offset_s);
            }
          } else {
            player.SeekOffset(seek_offset_s);
          }
          break;
        }
      }
      break;
    }
  }

exit:
  // V2.1 section 5.4 exit ordering: stop producing, drain the monitor output and
  // its borrowed result, release the renderer/textures/sources, release the
  // swapchain/surface/context, and only then SDL_Quit.
  shown_snapshot.reset();
#ifdef EYEQ_ENABLE_DECKLINK
  if (monitor) {
    const CloseStatus monitor_close = monitor->Close(5000);
    if (monitor_close != CloseStatus::Closed) {
      Logger->error("Monitor output did not drain cleanly: {} ({})", static_cast<int>(monitor_close),
                    monitor->last_result().reason);
      exit_code = 1;
    }
    monitor.reset();
  }
#endif
  player.Stop();
  coordinator.reset();
  window.Shutdown();
  SDL_Quit();
  return exit_code;
}
