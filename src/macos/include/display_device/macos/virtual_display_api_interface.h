/**
 * @file src/macos/include/display_device/macos/virtual_display_api_interface.h
 * @brief Declarations for the MacVirtualDisplayApiInterface.
 */
#pragma once

// system includes
#include <optional>
#include <string>

// local includes
#include "types.h"

namespace display_device {
  /**
   * @brief A virtual display to create on macOS.
   */
  struct MacVirtualDisplayParams {
    unsigned int m_width {};  ///< Width in pixels.
    unsigned int m_height {};  ///< Height in pixels.
    double m_refresh_rate {};  ///< Refresh rate in Hz.
    std::string m_name {};  ///< Name shown in System Settings.
  };

  /**
   * @brief Lowest level macOS API wrapper for virtual displays, so the logic around it can be tested.
   */
  class MacVirtualDisplayApiInterface {
  public:
    /**
     * @brief Default virtual destructor.
     */
    virtual ~MacVirtualDisplayApiInterface() = default;

    /**
     * @brief Check whether the console session is locked, or there is none (the login window).
     * @returns True if locked.
     */
    [[nodiscard]] virtual bool isSessionLocked() const = 0;

    /**
     * @brief Check whether the displays are asleep.
     * @returns True if the main display is asleep.
     */
    [[nodiscard]] virtual bool areDisplaysAsleep() const = 0;

    /**
     * @brief Create a virtual display, wait for it to come online, and select its mode.
     *
     * Blocks until the display is ready or creating it failed, which can take a few seconds.
     *
     * @param params The display to create.
     * @returns The new display's id, or an empty optional if it failed (and was removed again).
     */
    [[nodiscard]] virtual std::optional<MacDisplayId> createDisplay(const MacVirtualDisplayParams &params) = 0;

    /**
     * @brief Remove a display created by createDisplay, and wait for it to go offline.
     *
     * Blocks for up to about 10 seconds.
     *
     * @param display_id Display to remove.
     */
    virtual void removeDisplay(MacDisplayId display_id) = 0;
  };
}  // namespace display_device
