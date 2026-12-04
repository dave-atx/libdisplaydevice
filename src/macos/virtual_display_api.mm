/**
 * @file src/macos/virtual_display_api.mm
 * @brief Definitions for the MacVirtualDisplayApi.
 *
 * Uses CoreGraphics' private CGVirtualDisplay API (macOS 11 and later). There is no public API for this; the
 * other macOS virtual display tools use the same one. Built with ARC.
 */
// class header include
#include "display_device/macos/virtual_display_api.h"

// system includes
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <mutex>
#include <thread>
#include <unordered_map>

// platform includes
#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>

// local includes
#include "display_device/logging.h"

#if !__has_feature(objc_arc)
  #error "virtual_display_api.mm must be built with -fobjc-arc"
#endif

// ---- Private CoreGraphics API -------------------------------------------------------------------

@interface CGVirtualDisplayDescriptor: NSObject
@property (retain, nonatomic) NSString *name;
@property (nonatomic) unsigned int maxPixelsWide;
@property (nonatomic) unsigned int maxPixelsHigh;
@property (nonatomic) CGSize sizeInMillimeters;
@property (nonatomic) unsigned int serialNum;
@property (nonatomic) unsigned int productID;
@property (nonatomic) unsigned int vendorID;
@property (retain, nonatomic) dispatch_queue_t queue;
@end

@interface CGVirtualDisplayMode: NSObject
- (instancetype)initWithWidth:(NSUInteger)width height:(NSUInteger)height refreshRate:(double)refreshRate;
@end

@interface CGVirtualDisplaySettings: NSObject
@property (nonatomic) unsigned int hiDPI;
@property (retain, nonatomic) NSArray<CGVirtualDisplayMode *> *modes;
@end

@interface CGVirtualDisplay: NSObject
@property (readonly, nonatomic) CGDirectDisplayID displayID;
- (instancetype)initWithDescriptor:(CGVirtualDisplayDescriptor *)descriptor;
- (BOOL)applySettings:(CGVirtualDisplaySettings *)settings;
@end

// --------------------------------------------------------------------------------------------------

namespace display_device {
  namespace {
    using namespace std::chrono_literals;

    // A vendor id outside the range real panels use, and a fixed serial, so the display keeps the same device id
    // (see MacApiLayer::getDeviceId) and macOS remembers its arrangement from one display to the next.
    constexpr unsigned int VENDOR_ID {0x5644};  ///< Display vendor id ("VD").
    constexpr unsigned int PRODUCT_ID {0x0001};  ///< Display product id.
    constexpr unsigned int SERIAL_NUMBER {0x53554E31};  ///< Fixed display serial.
    constexpr auto ONLINE_TIMEOUT {5s};  ///< How long a new display may take to come online.
    constexpr auto OFFLINE_TIMEOUT {10s};  ///< How long a removed display may take to go offline.
    constexpr auto MODE_TIMEOUT {2s};  ///< How long to wait for a new display's modes to be listed.
    constexpr auto POLL_INTERVAL {50ms};  ///< Interval between display state checks.

    /**
     * @brief CGVirtualDisplay's callback queue. It finishes a removal there, so nothing may block on it.
     * @returns The queue.
     */
    dispatch_queue_t callbackQueue() {
      static dispatch_queue_t queue {dispatch_queue_create("libdisplaydevice.virtual-display", DISPATCH_QUEUE_SERIAL)};
      return queue;
    }

    /**
     * @brief Check whether a display is in the online list. CGDisplayIsOnline keeps answering true for a removed display.
     * @param display_id Display to look for.
     * @returns True if it is online.
     */
    [[nodiscard]] bool isOnline(const CGDirectDisplayID display_id) {
      std::array<CGDirectDisplayID, 32> ids {};
      uint32_t count {0};
      if (CGGetOnlineDisplayList(static_cast<uint32_t>(ids.size()), ids.data(), &count) != kCGErrorSuccess) {
        return false;
      }
      return std::find(ids.begin(), ids.begin() + count, display_id) != ids.begin() + count;
    }

    /**
     * @brief Wait up to OFFLINE_TIMEOUT for a removed display to go offline.
     * @param display_id Display that was removed.
     */
    void waitOffline(const CGDirectDisplayID display_id) {
      const auto deadline {std::chrono::steady_clock::now() + OFFLINE_TIMEOUT};
      while (isOnline(display_id) && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(POLL_INTERVAL);
      }
      if (isOnline(display_id)) {
        DD_LOG(warning) << "Virtual display " << display_id << " is still online 10 seconds after its removal.";
      }
    }

    /**
     * @brief Select a display's mode at exactly the given size, retrying while its modes aren't listed yet.
     *
     * Right after a display with the same serial was removed, a new one can come online before its modes are listed.
     *
     * @param display_id Display to configure.
     * @param params The mode to select.
     * @returns True if selected.
     */
    [[nodiscard]] bool selectMode(const CGDirectDisplayID display_id, const MacVirtualDisplayParams &params) {
      CGError error {kCGErrorFailure};
      CFIndex mode_count {0};
      bool found {false};
      const auto deadline {std::chrono::steady_clock::now() + MODE_TIMEOUT};
      do {
        NSDictionary *options {
          @{(__bridge NSString *) kCGDisplayShowDuplicateLowResolutionModes: @YES}
        };
        const CFArrayRef modes {CGDisplayCopyAllDisplayModes(display_id, (__bridge CFDictionaryRef) options)};
        mode_count = modes ? CFArrayGetCount(modes) : 0;
        CGDisplayModeRef chosen {nullptr};
        for (CFIndex i = 0; i < mode_count; ++i) {
          const auto candidate {(CGDisplayModeRef) CFArrayGetValueAtIndex(modes, i)};
          const bool same_size {CGDisplayModeGetPixelWidth(candidate) == params.m_width && CGDisplayModeGetPixelHeight(candidate) == params.m_height && CGDisplayModeGetWidth(candidate) == params.m_width};
          if (same_size && (!chosen || std::fabs(CGDisplayModeGetRefreshRate(candidate) - params.m_refresh_rate) < std::fabs(CGDisplayModeGetRefreshRate(chosen) - params.m_refresh_rate))) {
            chosen = candidate;
          }
        }
        found = chosen != nullptr;
        if (chosen) {
          CGDisplayConfigRef config {nullptr};
          error = CGBeginDisplayConfiguration(&config);
          if (error == kCGErrorSuccess) {
            error = CGConfigureDisplayWithDisplayMode(config, display_id, chosen, nullptr);
            if (error == kCGErrorSuccess) {
              error = CGCompleteDisplayConfiguration(config, kCGConfigureForAppOnly);
            } else {
              CGCancelDisplayConfiguration(config);
            }
          }
        }
        if (modes) {
          CFRelease(modes);
        }
        if (error == kCGErrorSuccess) {
          return true;
        }
        std::this_thread::sleep_for(POLL_INTERVAL);
      } while (std::chrono::steady_clock::now() < deadline);

      DD_LOG(error) << "Virtual display " << display_id << ": " << mode_count << " modes listed, " << (found ? "selecting " : "none at ")
                    << params.m_width << 'x' << params.m_height << " failed (CGError " << error << ").";
      return false;
    }
  }  // namespace

  /**
   * @brief The displays held.
   */
  struct MacVirtualDisplayApi::Impl {
    std::mutex m_mutex;  ///< Guards m_displays.
    std::unordered_map<MacDisplayId, CGVirtualDisplay *> m_displays;  ///< Each display exists while its object is held here.
  };

  MacVirtualDisplayApi::MacVirtualDisplayApi():
      m_impl {std::make_unique<Impl>()} {}

  MacVirtualDisplayApi::~MacVirtualDisplayApi() {
    std::vector<MacDisplayId> display_ids;
    {
      std::lock_guard lock {m_impl->m_mutex};
      for (const auto &[display_id, display] : m_impl->m_displays) {
        display_ids.push_back(display_id);
      }
    }
    for (const auto display_id : display_ids) {
      removeDisplay(display_id);
    }
  }

  bool MacVirtualDisplayApi::isSessionLocked() const {
    const CFDictionaryRef session {CGSessionCopyCurrentDictionary()};
    if (!session) {
      return true;  // No GUI session, e.g. at the login window.
    }
    const auto locked {(CFBooleanRef) CFDictionaryGetValue(session, CFSTR("CGSSessionScreenIsLocked"))};
    const bool result {locked && CFBooleanGetValue(locked)};
    CFRelease(session);
    return result;
  }

  bool MacVirtualDisplayApi::areDisplaysAsleep() const {
    return CGDisplayIsAsleep(CGMainDisplayID());
  }

  std::optional<MacDisplayId> MacVirtualDisplayApi::createDisplay(const MacVirtualDisplayParams &params) {
    @autoreleasepool {
      const Class display_class {NSClassFromString(@"CGVirtualDisplay")};
      if (!display_class) {
        DD_LOG(error) << "CGVirtualDisplay isn't available on this version of macOS.";
        return std::nullopt;
      }

      CGVirtualDisplayDescriptor *descriptor {[[NSClassFromString(@"CGVirtualDisplayDescriptor") alloc] init]};
      descriptor.name = [NSString stringWithUTF8String:params.m_name.c_str()];
      descriptor.maxPixelsWide = params.m_width;
      descriptor.maxPixelsHigh = params.m_height;
      // Claim a 96 ppi panel: macOS marks the "default" mode from the physical size, and games and Wine reset to
      // that default on fullscreen changes. At 96 ppi the default is the native mode; denser panels default to a
      // smaller mode (2560x1440 at 163 ppi defaulted to 1280x720). At 3840x2160 macOS marks 1920x1080 as the
      // default at any density.
      constexpr double mm_per_pixel {25.4 / 96.0};
      descriptor.sizeInMillimeters = CGSizeMake(params.m_width * mm_per_pixel, params.m_height * mm_per_pixel);
      descriptor.vendorID = VENDOR_ID;
      descriptor.productID = PRODUCT_ID;
      descriptor.serialNum = SERIAL_NUMBER;
      descriptor.queue = callbackQueue();

      CGVirtualDisplay *display {[[display_class alloc] initWithDescriptor:descriptor]};
      if (!display || display.displayID == kCGNullDirectDisplay) {
        DD_LOG(error) << "WindowServer refused to create a virtual display.";
        return std::nullopt;
      }
      const CGDirectDisplayID display_id {display.displayID};

      const auto fail {[&display, display_id](const char *message) -> std::optional<MacDisplayId> {
        DD_LOG(error) << "Virtual display " << display_id << ": " << message;
        display = nil;
        waitOffline(display_id);
        return std::nullopt;
      }};

      // One mode at exactly the requested size. macOS adds its own standard modes up to the maximum.
      CGVirtualDisplaySettings *settings {[[NSClassFromString(@"CGVirtualDisplaySettings") alloc] init]};
      settings.hiDPI = 0;
      settings.modes = @[[[NSClassFromString(@"CGVirtualDisplayMode") alloc] initWithWidth:params.m_width height:params.m_height refreshRate:params.m_refresh_rate]];
      if (![display applySettings:settings]) {
        return fail("failed to apply the mode.");
      }

      const auto deadline {std::chrono::steady_clock::now() + ONLINE_TIMEOUT};
      while (!isOnline(display_id)) {
        if (std::chrono::steady_clock::now() >= deadline) {
          return fail("it didn't come online in time.");
        }
        std::this_thread::sleep_for(POLL_INTERVAL);
      }

      // A new display can land in a mirror set with an existing one; break that.
      if (CGDisplayIsInMirrorSet(display_id)) {
        CGDisplayConfigRef config {nullptr};
        if (CGBeginDisplayConfiguration(&config) == kCGErrorSuccess) {
          CGConfigureDisplayMirrorOfDisplay(config, display_id, kCGNullDirectDisplay);
          CGCompleteDisplayConfiguration(config, kCGConfigureForAppOnly);
        }
      }

      if (!selectMode(display_id, params)) {
        return fail("couldn't select the mode.");
      }

      std::lock_guard lock {m_impl->m_mutex};
      m_impl->m_displays[display_id] = display;
      return display_id;
    }
  }

  void MacVirtualDisplayApi::removeDisplay(const MacDisplayId display_id) {
    {
      std::lock_guard lock {m_impl->m_mutex};
      // Erasing releases the object, which removes the display.
      if (m_impl->m_displays.erase(display_id) == 0) {
        return;
      }
    }
    waitOffline(display_id);
  }
}  // namespace display_device
