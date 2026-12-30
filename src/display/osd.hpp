#pragma once

#include <string>
#include <vector>

#include <SDL3_ttf/SDL_ttf.h>
#include <libplacebo/gpu.h>

#include "render.hpp"

namespace EYEQ {

struct OsdEntry {
  std::string text;
  int x, y; // Target position (pixel coordinates)
};

struct OsdHelpRow {
  std::string key;
  std::string desc; // Empty for header/section rows
};

class OsdManager {
public:
  OsdManager(pl_gpu gpu, float pixel_density);
  ~OsdManager();

  /**
   * @brief Whether a usable system font can be loaded
   *
   * Explicit environment precondition for callers that want to decide whether
   * to create an OSD at all, instead of catching construction failures.
   */
  static bool FontAvailable();

  /**
   * @brief Compose complete OSD overlay (same size as window, transparent background)
   *        Includes text info, optional progress bar, and optional centered hotkey help panel
   *
   * @param window_w Window width (pixels)
   * @param window_h Window height (pixels)
   * @param entries OSD text entries (position and content)
   * @param progress Playback progress [0, 1]; negative disables the progress bar
   * @param help_rows Optional two-column hotkey help rows rendered in a centered panel
   * @return OSD overlay texture; returns nullptr if no content
   */
  pl_tex ComposeOverlay(int window_w, int window_h, const std::vector<OsdEntry> &entries, float progress,
                        const std::vector<OsdHelpRow> &help_rows = {});

  int GetTextHeight() const;
  int GetTextWidth(const std::string &text) const;

private:
  pl_gpu gpu_;
  float pixel_density_;
  TTF_Font *font_ = nullptr;

  pl_tex overlay_tex_ = nullptr;
  int last_overlay_w_ = 0;
  int last_overlay_h_ = 0;

  // Cache detection
  std::string last_composed_;
  float last_progress_ = -1.0f;

  void InitFont();
};

}; // namespace EYEQ
