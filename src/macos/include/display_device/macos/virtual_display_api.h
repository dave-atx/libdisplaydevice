/**
 * @file src/macos/include/display_device/macos/virtual_display_api.h
 * @brief Declarations for the MacVirtualDisplayApi.
 */
#pragma once

// system includes
#include <memory>

// local includes
#include "virtual_display_api_interface.h"

namespace display_device {
  /**
   * @brief Default implementation for the MacVirtualDisplayApiInterface, using CoreGraphics' private
   *        CGVirtualDisplay API (macOS 11 and later).
   *
   * A display exists while this object holds it, and goes away with the process.
   *
   * @warning CoreGraphics only updates a process's view of the displays from window server events delivered to
   *          the main run loop of an app. The process's main thread must run an NSApplication event loop
   *          (`[NSApp run]`; a bare CFRunLoop isn't enough), otherwise a display added after the process first
   *          used CoreGraphics lists no modes and createDisplay fails.
   */
  class MacVirtualDisplayApi: public MacVirtualDisplayApiInterface {
  public:
    /**
     * @brief Default constructor for the class.
     */
    MacVirtualDisplayApi();

    /**
     * @brief Destructor. Removes any display still held.
     */
    ~MacVirtualDisplayApi() override;

    MacVirtualDisplayApi(const MacVirtualDisplayApi &) = delete;  ///< Copy constructor.
    MacVirtualDisplayApi &operator=(const MacVirtualDisplayApi &) = delete;  ///< Copy assignment operator.
    MacVirtualDisplayApi(MacVirtualDisplayApi &&) = delete;  ///< Move constructor.
    MacVirtualDisplayApi &operator=(MacVirtualDisplayApi &&) = delete;  ///< Move assignment operator.

    /**
     * @copydoc MacVirtualDisplayApiInterface::isSessionLocked
     */
    [[nodiscard]] bool isSessionLocked() const override;

    /**
     * @copydoc MacVirtualDisplayApiInterface::areDisplaysAsleep
     */
    [[nodiscard]] bool areDisplaysAsleep() const override;

    /**
     * @copydoc MacVirtualDisplayApiInterface::createDisplay
     */
    [[nodiscard]] std::optional<MacDisplayId> createDisplay(const MacVirtualDisplayParams &params) override;

    /**
     * @copydoc MacVirtualDisplayApiInterface::removeDisplay
     */
    void removeDisplay(MacDisplayId display_id) override;

  private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;  ///< The displays held, in Objective-C types.
  };
}  // namespace display_device
