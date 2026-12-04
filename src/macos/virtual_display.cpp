/**
 * @file src/macos/virtual_display.cpp
 * @brief Definitions for the macOS virtual display.
 */
// class header include
#include "display_device/macos/virtual_display.h"

// system includes
#include <algorithm>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <variant>

// local includes
#include "display_device/logging.h"

namespace display_device {
  namespace {
    /**
     * @brief Reason given for the display sleep assertion held while the display is in use.
     */
    constexpr std::string_view ASSERTION_REASON {"libdisplaydevice virtual display"};

    /**
     * @brief Name used when the spec has none.
     */
    constexpr std::string_view DEFAULT_NAME {"Virtual Display"};

    /**
     * @brief Get a refresh rate in Hz.
     * @param refresh_rate Refresh rate.
     * @returns The rate, or 0 for a zero denominator.
     */
    [[nodiscard]] double toHz(const FloatingPoint &refresh_rate) {
      if (const auto *rational {std::get_if<Rational>(&refresh_rate)}) {
        return rational->m_denominator == 0 ? 0.0 : static_cast<double>(rational->m_numerator) / rational->m_denominator;
      }
      return std::get<double>(refresh_rate);
    }

    /**
     * @brief Check whether CGVirtualDisplay can be asked for a mode.
     * @param spec The display to create.
     * @returns True if it's in range.
     */
    [[nodiscard]] bool isSupportedMode(const VirtualDisplaySpec &spec) {
      const auto hz {toHz(spec.m_refresh_rate)};
      return spec.m_resolution.m_width >= 640 && spec.m_resolution.m_height >= 480 &&
             spec.m_resolution.m_width <= 7680 && spec.m_resolution.m_height <= 4320 &&
             hz >= 24.0 && hz <= 240.0;
    }

    /**
     * @brief Describe a spec's mode for the log.
     * @param spec The display.
     * @returns E.g. "1920x1080@60".
     */
    [[nodiscard]] std::string describe(const VirtualDisplaySpec &spec) {
      std::ostringstream stream;
      stream << spec.m_resolution.m_width << 'x' << spec.m_resolution.m_height << '@' << toHz(spec.m_refresh_rate);
      return stream.str();
    }
  }  // namespace

  MacVirtualDisplay::MacVirtualDisplay(std::shared_ptr<MacVirtualDisplayApiInterface> vd_api, std::shared_ptr<MacApiLayerInterface> m_api, const MacVirtualDisplayTimings timings):
      m_vd_api {std::move(vd_api)},
      m_m_api {std::move(m_api)},
      m_timings {timings} {
    if (!m_vd_api) {
      throw std::invalid_argument {"Nullptr provided for MacVirtualDisplayApiInterface in MacVirtualDisplay!"};
    }
    if (!m_m_api) {
      throw std::invalid_argument {"Nullptr provided for MacApiLayerInterface in MacVirtualDisplay!"};
    }
    m_worker = std::thread {[this]() {
      workerLoop();
    }};
  }

  MacVirtualDisplay::~MacVirtualDisplay() {
    {
      std::lock_guard lock {m_mutex};
      m_stop = true;
    }
    m_cv.notify_all();
    m_worker.join();

    // The worker is gone; finish whatever it didn't.
    if (m_display_id) {
      if (m_pending) {
        DD_LOG(warning) << "Removing virtual display " << *m_display_id << " while its removal is pending.";
      }
      queueRemoval();
    }
    if (m_removal) {
      m_vd_api->removeDisplay(m_removal->m_display_id);
      if (m_removal->m_assertion) {
        static_cast<void>(m_m_api->releasePowerAssertion(*m_removal->m_assertion));
      }
    }
  }

  VirtualDisplayStatus MacVirtualDisplay::createDisplay(const VirtualDisplaySpec &spec) {
    std::unique_lock lock {m_mutex};

    if (const auto status {unsafeStatus()}) {
      DD_LOG(warning) << "Not creating a virtual display: " << (*status == VirtualDisplayStatus::SessionLocked ? "the session is locked." : "the displays are asleep.");
      return *status;
    }
    if (!isSupportedMode(spec)) {
      DD_LOG(error) << "Unsupported virtual display mode " << describe(spec) << '.';
      return VirtualDisplayStatus::UnsupportedMode;
    }

    if (m_display_id) {
      if (m_spec == spec) {
        if (m_pending) {
          DD_LOG(info) << "Keeping virtual display " << *m_display_id << " that was waiting for removal.";
          m_pending = false;
          m_safe_since.reset();
        } else {
          DD_LOG(info) << "Reusing virtual display " << *m_display_id << '.';
        }
        if (!m_assertion) {
          m_assertion = m_m_api->createDisplaySleepAssertion(std::string {ASSERTION_REASON});
        }
        return VirtualDisplayStatus::Ok;
      }
      // Safe now (checked above), so it can go.
      queueRemoval();
    }

    // A display with the same serial is refused while an earlier one is still online.
    m_cv.wait(lock, [this]() {
      return !m_removal && !m_removing;
    });

    // Display sleep is global, and usually locks the session.
    m_assertion = m_m_api->createDisplaySleepAssertion(std::string {ASSERTION_REASON});
    const auto display_id {m_vd_api->createDisplay({
      .m_width = spec.m_resolution.m_width,
      .m_height = spec.m_resolution.m_height,
      .m_refresh_rate = toHz(spec.m_refresh_rate),
      .m_name = spec.m_name.empty() ? std::string {DEFAULT_NAME} : spec.m_name,
    })};
    if (!display_id) {
      releaseAssertion();
      return VirtualDisplayStatus::Failed;
    }

    m_display_id = display_id;
    m_spec = spec;
    DD_LOG(info) << "Virtual display " << *display_id << " ready at " << describe(spec) << '.';
    return VirtualDisplayStatus::Ok;
  }

  void MacVirtualDisplay::removeDisplay() {
    std::lock_guard lock {m_mutex};
    if (!m_display_id || m_pending) {
      return;
    }

    if (unsafeStatus()) {
      // Keep it until removing it is safe, and let the Mac sleep meanwhile.
      DD_LOG(info) << "Keeping virtual display " << *m_display_id << " until the session is unlocked and awake.";
      m_pending = true;
      m_safe_since.reset();
      releaseAssertion();
    } else {
      queueRemoval();
    }
    m_cv.notify_all();
  }

  std::optional<std::string> MacVirtualDisplay::getDisplayName() const {
    std::lock_guard lock {m_mutex};
    if (!m_display_id || m_pending) {
      return std::nullopt;
    }
    return std::to_string(*m_display_id);
  }

  bool MacVirtualDisplay::isRemovalPending() const {
    std::lock_guard lock {m_mutex};
    return m_pending;
  }

  std::optional<VirtualDisplayStatus> MacVirtualDisplay::unsafeStatus() const {
    if (m_vd_api->isSessionLocked()) {
      return VirtualDisplayStatus::SessionLocked;
    }
    if (m_vd_api->areDisplaysAsleep()) {
      return VirtualDisplayStatus::DisplaysAsleep;
    }
    return std::nullopt;
  }

  void MacVirtualDisplay::queueRemoval() {
    m_removal = Removal {.m_display_id = *m_display_id, .m_assertion = std::exchange(m_assertion, std::nullopt)};
    m_display_id.reset();
    m_spec = {};
    m_pending = false;
    m_safe_since.reset();
    m_cv.notify_all();
  }

  void MacVirtualDisplay::releaseAssertion() {
    if (m_assertion) {
      static_cast<void>(m_m_api->releasePowerAssertion(*m_assertion));
      m_assertion.reset();
    }
  }

  void MacVirtualDisplay::workerLoop() {
    std::unique_lock lock {m_mutex};
    while (!m_stop) {
      if (m_removal) {
        const auto removal {*std::exchange(m_removal, std::nullopt)};
        m_removing = true;
        lock.unlock();

        DD_LOG(info) << "Removing virtual display " << removal.m_display_id << '.';
        m_vd_api->removeDisplay(removal.m_display_id);
        // Display sleep stays off until it's actually gone.
        if (removal.m_assertion) {
          static_cast<void>(m_m_api->releasePowerAssertion(*removal.m_assertion));
        }
        DD_LOG(info) << "Virtual display " << removal.m_display_id << " removed.";

        lock.lock();
        m_removing = false;
        m_cv.notify_all();
        continue;
      }

      if (m_pending) {
        auto wait {m_timings.m_unlock_poll_interval};
        const auto now {std::chrono::steady_clock::now()};
        if (unsafeStatus()) {
          m_safe_since.reset();
        } else if (!m_safe_since) {
          m_safe_since = now;
          wait = std::min(wait, m_timings.m_after_unlock_delay);
        } else if (now - *m_safe_since >= m_timings.m_after_unlock_delay) {
          queueRemoval();
          continue;
        } else {
          wait = std::min(wait, std::chrono::duration_cast<std::chrono::milliseconds>(m_timings.m_after_unlock_delay - (now - *m_safe_since)) + std::chrono::milliseconds {1});
        }
        m_cv.wait_for(lock, wait, [this]() {
          return m_stop || m_removal || !m_pending;
        });
        continue;
      }

      m_cv.wait(lock, [this]() {
        return m_stop || m_removal || m_pending;
      });
    }
  }
}  // namespace display_device
