/**
 * @file src/macos/include/display_device/macos/virtual_display.h
 * @brief Declarations for the macOS virtual display.
 */
#pragma once

// system includes
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

// local includes
#include "display_device/virtual_display_interface.h"
#include "mac_api_layer_interface.h"
#include "virtual_display_api_interface.h"

namespace display_device {
  /**
   * @brief How MacVirtualDisplay waits for a safe moment to remove a display.
   */
  struct MacVirtualDisplayTimings {
    std::chrono::milliseconds m_unlock_poll_interval {2000};  ///< How often to check for the unlock while a removal is pending.
    std::chrono::milliseconds m_after_unlock_delay {3000};  ///< How long it must stay safe before the removal, as WindowServer settles after an unlock.
  };

  /**
   * @brief macOS implementation of VirtualDisplayInterface.
   *
   * Never adds or removes a display while the session is locked or the displays are asleep. WindowServer
   * defers the change then, and processing it later has left WindowServer unable to capture any display until a
   * forced restart. So createDisplay refuses, and removeDisplay keeps the display (letting the Mac sleep) until it
   * has been safe for a few seconds. For the same reason, callers must not force-wake the displays while a removal
   * is pending.
   *
   * Every display gets the same vendor, product and serial number, so its device id stays the same and macOS
   * remembers its arrangement.
   *
   * @see MacVirtualDisplayApi for the main thread requirement.
   */
  class MacVirtualDisplay: public VirtualDisplayInterface {
  public:
    /**
     * @brief Default constructor for the class.
     * @param vd_api A pointer to the macOS virtual display API. Will throw on nullptr.
     * @param m_api A pointer to the macOS API layer, for the display sleep assertion. Will throw on nullptr.
     * @param timings How to wait for a safe removal.
     */
    MacVirtualDisplay(std::shared_ptr<MacVirtualDisplayApiInterface> vd_api, std::shared_ptr<MacApiLayerInterface> m_api, MacVirtualDisplayTimings timings = {});

    /**
     * @brief Destructor. Removes the display, waiting for it to go offline, even if that isn't safe:
     *        it would go away with the process anyway.
     */
    ~MacVirtualDisplay() override;

    MacVirtualDisplay(const MacVirtualDisplay &) = delete;  ///< Copy constructor.
    MacVirtualDisplay &operator=(const MacVirtualDisplay &) = delete;  ///< Copy assignment operator.
    MacVirtualDisplay(MacVirtualDisplay &&) = delete;  ///< Move constructor.
    MacVirtualDisplay &operator=(MacVirtualDisplay &&) = delete;  ///< Move assignment operator.

    /**
     * @copydoc VirtualDisplayInterface::createDisplay
     *
     * Holds display sleep off while the display is up. Blocks until any earlier removal has finished.
     */
    [[nodiscard]] VirtualDisplayStatus createDisplay(const VirtualDisplaySpec &spec) override;

    /**
     * @copydoc VirtualDisplayInterface::removeDisplay
     */
    void removeDisplay() override;

    /**
     * @copydoc VirtualDisplayInterface::getDisplayName
     */
    [[nodiscard]] std::optional<std::string> getDisplayName() const override;

    /**
     * @copydoc VirtualDisplayInterface::isRemovalPending
     */
    [[nodiscard]] bool isRemovalPending() const override;

  private:
    /**
     * @brief A display handed to the worker for removal.
     */
    struct Removal {
      MacDisplayId m_display_id {};  ///< Display to remove.
      std::optional<MacPowerAssertionId> m_assertion {};  ///< Display sleep assertion to release once it's offline.
    };

    /**
     * @brief Why adding or removing a display isn't safe right now, if it isn't.
     * @returns VirtualDisplayStatus::SessionLocked, VirtualDisplayStatus::DisplaysAsleep, or an empty optional.
     */
    [[nodiscard]] std::optional<VirtualDisplayStatus> unsafeStatus() const;

    /**
     * @brief Hand the display to the worker for removal. Call with m_mutex held and a display up.
     */
    void queueRemoval();

    /**
     * @brief Release the display sleep assertion, if held. Call with m_mutex held.
     */
    void releaseAssertion();

    /**
     * @brief Remove queued displays, and watch for the moment a pending removal becomes safe.
     */
    void workerLoop();

    std::shared_ptr<MacVirtualDisplayApiInterface> m_vd_api;  ///< macOS virtual display API.
    std::shared_ptr<MacApiLayerInterface> m_m_api;  ///< macOS API layer.
    MacVirtualDisplayTimings m_timings;  ///< How to wait for a safe removal.

    mutable std::mutex m_mutex;  ///< Guards everything below.
    std::condition_variable m_cv;  ///< Signals the worker, and waiters for a finished removal.
    std::optional<MacDisplayId> m_display_id {};  ///< The display, while up (including while its removal is pending).
    VirtualDisplaySpec m_spec {};  ///< The display's spec.
    std::optional<MacPowerAssertionId> m_assertion {};  ///< Display sleep assertion held while the display is in use.
    bool m_pending {false};  ///< Removal waits until it is safe.
    std::optional<std::chrono::steady_clock::time_point> m_safe_since {};  ///< When a pending removal was first seen to be safe.
    std::optional<Removal> m_removal {};  ///< Display queued for the worker to remove.
    bool m_removing {false};  ///< The worker is removing a display.
    bool m_stop {false};  ///< Asks the worker to exit.
    std::thread m_worker;  ///< Runs workerLoop. Last, so it starts after everything it uses.
  };
}  // namespace display_device
