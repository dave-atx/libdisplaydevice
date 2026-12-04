/**
 * @file src/common/include/display_device/virtual_display_interface.h
 * @brief Declarations for virtual display interfaces.
 */
#pragma once

// system includes
#include <optional>
#include <string>

// local includes
#include "types.h"

namespace display_device {
  /**
   * @brief The display to create.
   */
  struct VirtualDisplaySpec {
    Resolution m_resolution {};  ///< Resolution in pixels.
    FloatingPoint m_refresh_rate {};  ///< Refresh rate in Hz.
    std::string m_name {};  ///< Name shown in the system's display settings. Platforms may use a default when empty.

    /**
     * @brief Comparator for strict equality.
     */
    friend bool operator==(const VirtualDisplaySpec &lhs, const VirtualDisplaySpec &rhs) = default;
  };

  /**
   * @brief Result of a VirtualDisplayInterface::createDisplay call.
   */
  enum class VirtualDisplayStatus {
    Ok,  ///< The display is up.
    SessionLocked,  ///< Refused: the user session is locked, or there is none.
    DisplaysAsleep,  ///< Refused: the displays are asleep.
    UnsupportedMode,  ///< Refused: the platform can't create a display at this mode.
    Failed  ///< The platform failed to create the display.
  };

  /**
   * @brief Cross-platform API for a virtual display to capture from, such as one at a streaming client's mode.
   *
   * An implementation manages one display at a time. It does not change any other display's settings.
   */
  class VirtualDisplayInterface {
  public:
    /**
     * @brief Default virtual destructor.
     */
    virtual ~VirtualDisplayInterface() = default;

    /**
     * @brief Create the display, or keep the one already up if it matches the spec.
     *
     * A display that doesn't match is removed first. A display whose removal is pending (see isRemovalPending)
     * is kept if it matches.
     *
     * @param spec The display to create.
     * @returns VirtualDisplayStatus::Ok once the display is up at the requested mode, otherwise why it isn't.
     */
    [[nodiscard]] virtual VirtualDisplayStatus createDisplay(const VirtualDisplaySpec &spec) = 0;

    /**
     * @brief Remove the display.
     *
     * Returns without waiting for the platform to finish removing it. If removing it isn't safe right now,
     * the removal is pending until it is. Does nothing without a display.
     */
    virtual void removeDisplay() = 0;

    /**
     * @brief Get the display's capture selector, in the form SettingsManagerInterface::getDisplayName returns.
     * @returns The selector while the display is up and its removal isn't pending, or an empty optional.
     */
    [[nodiscard]] virtual std::optional<std::string> getDisplayName() const = 0;

    /**
     * @brief Check whether a removal is waiting until it is safe to remove the display.
     *
     * Callers should avoid waking the displays meanwhile.
     *
     * @returns True while a removal is pending.
     */
    [[nodiscard]] virtual bool isRemovalPending() const = 0;
  };
}  // namespace display_device
