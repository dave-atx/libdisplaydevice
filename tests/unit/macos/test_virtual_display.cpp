// system includes
#include <atomic>
#include <chrono>
#include <functional>
#include <gmock/gmock.h>
#include <stdexcept>
#include <thread>

// local includes
#include "display_device/macos/virtual_display.h"
#include "fixtures/fixtures.h"
#include "utils/mock_mac_api_layer.h"
#include "utils/mock_mac_virtual_display_api.h"

namespace {
  using namespace std::chrono_literals;

  // Convenience keywords for GMock
  using ::testing::_;
  using ::testing::AnyNumber;
  using ::testing::Field;
  using ::testing::HasSubstr;
  using ::testing::InSequence;
  using ::testing::Invoke;
  using ::testing::Return;
  using ::testing::StrictMock;

  /**
   * @brief Wait up to a second for a condition the worker thread brings about.
   */
  bool eventually(const std::function<bool()> &condition) {
    const auto deadline {std::chrono::steady_clock::now() + 1s};
    while (!condition()) {
      if (std::chrono::steady_clock::now() >= deadline) {
        return false;
      }
      std::this_thread::sleep_for(5ms);
    }
    return true;
  }

  // Test fixture(s) for this file
  class MacVirtualDisplayTest: public BaseTest {
  public:
    void SetUp() override {
      BaseTest::SetUp();
      EXPECT_CALL(*m_vd_api, isSessionLocked()).Times(AnyNumber()).WillRepeatedly(Invoke([this]() {
        return m_locked.load();
      }));
      EXPECT_CALL(*m_vd_api, areDisplaysAsleep()).Times(AnyNumber()).WillRepeatedly(Invoke([this]() {
        return m_asleep.load();
      }));
    }

    /**
     * @brief Expect a display to be created, and its sleep assertion taken.
     */
    void expectCreate(const display_device::MacDisplayId display_id, const display_device::MacPowerAssertionId assertion_id) {
      EXPECT_CALL(*m_layer, createDisplaySleepAssertion("libdisplaydevice virtual display")).WillOnce(Return(assertion_id));
      EXPECT_CALL(*m_vd_api, createDisplay(_)).WillOnce(Return(display_id));
    }

    /**
     * @brief Expect a display to be removed, then its sleep assertion released.
     */
    void expectRemove(const display_device::MacDisplayId display_id, const display_device::MacPowerAssertionId assertion_id) {
      InSequence sequence;
      EXPECT_CALL(*m_vd_api, removeDisplay(display_id)).WillOnce(Invoke([this](auto) {
        ++m_removed;
      }));
      EXPECT_CALL(*m_layer, releasePowerAssertion(assertion_id)).WillOnce(Return(true));
    }

    std::atomic<bool> m_locked {false};
    std::atomic<bool> m_asleep {false};
    std::atomic<int> m_removed {0};
    std::shared_ptr<StrictMock<display_device::MockMacVirtualDisplayApi>> m_vd_api {std::make_shared<StrictMock<display_device::MockMacVirtualDisplayApi>>()};
    std::shared_ptr<StrictMock<display_device::MockMacApiLayer>> m_layer {std::make_shared<StrictMock<display_device::MockMacApiLayer>>()};
    display_device::VirtualDisplaySpec m_spec {.m_resolution = {1920, 1080}, .m_refresh_rate = 60.0, .m_name = "Test"};
  };

  /**
   * @brief Timings short enough for tests.
   */
  constexpr display_device::MacVirtualDisplayTimings TEST_TIMINGS {.m_unlock_poll_interval = 10ms, .m_after_unlock_delay = 50ms};

  // Specialized TEST macro(s) for this test file
#define TEST_F_S(...) DD_MAKE_TEST(TEST_F, MacVirtualDisplayTest, __VA_ARGS__)
}  // namespace

TEST_F_S(NullptrProvided) {
  EXPECT_THAT([this]() {
    const display_device::MacVirtualDisplay display(nullptr, m_layer);
  },
              ThrowsMessage<std::invalid_argument>(HasSubstr("Nullptr provided for MacVirtualDisplayApiInterface in MacVirtualDisplay!")));
  EXPECT_THAT([this]() {
    const display_device::MacVirtualDisplay display(m_vd_api, nullptr);
  },
              ThrowsMessage<std::invalid_argument>(HasSubstr("Nullptr provided for MacApiLayerInterface in MacVirtualDisplay!")));
}

TEST_F_S(RefusesWhileLocked) {
  display_device::MacVirtualDisplay display {m_vd_api, m_layer, TEST_TIMINGS};
  m_locked = true;
  EXPECT_EQ(display.createDisplay(m_spec), display_device::VirtualDisplayStatus::SessionLocked);
  EXPECT_FALSE(display.getDisplayName().has_value());
}

TEST_F_S(RefusesWhileAsleep) {
  display_device::MacVirtualDisplay display {m_vd_api, m_layer, TEST_TIMINGS};
  m_asleep = true;
  EXPECT_EQ(display.createDisplay(m_spec), display_device::VirtualDisplayStatus::DisplaysAsleep);
  EXPECT_FALSE(display.getDisplayName().has_value());
}

TEST_F_S(RefusesUnsupportedModes) {
  display_device::MacVirtualDisplay display {m_vd_api, m_layer, TEST_TIMINGS};
  EXPECT_EQ(display.createDisplay({.m_resolution = {320, 240}, .m_refresh_rate = 60.0}), display_device::VirtualDisplayStatus::UnsupportedMode);
  EXPECT_EQ(display.createDisplay({.m_resolution = {8192, 4320}, .m_refresh_rate = 60.0}), display_device::VirtualDisplayStatus::UnsupportedMode);
  EXPECT_EQ(display.createDisplay({.m_resolution = {1920, 1080}, .m_refresh_rate = 1000.0}), display_device::VirtualDisplayStatus::UnsupportedMode);
  EXPECT_EQ(display.createDisplay({.m_resolution = {1920, 1080}, .m_refresh_rate = display_device::Rational {60, 0}}), display_device::VirtualDisplayStatus::UnsupportedMode);
}

TEST_F_S(CreatesDisplay) {
  display_device::MacVirtualDisplay display {m_vd_api, m_layer, TEST_TIMINGS};
  EXPECT_CALL(*m_layer, createDisplaySleepAssertion(_)).WillOnce(Return(7));
  EXPECT_CALL(*m_vd_api, createDisplay(AllOf(Field(&display_device::MacVirtualDisplayParams::m_width, 1920), Field(&display_device::MacVirtualDisplayParams::m_height, 1080), Field(&display_device::MacVirtualDisplayParams::m_refresh_rate, 59.94), Field(&display_device::MacVirtualDisplayParams::m_name, "Test"))))
    .WillOnce(Return(42));

  EXPECT_EQ(display.createDisplay({.m_resolution = {1920, 1080}, .m_refresh_rate = display_device::Rational {5994, 100}, .m_name = "Test"}), display_device::VirtualDisplayStatus::Ok);
  EXPECT_EQ(display.getDisplayName(), std::optional<std::string> {"42"});
  EXPECT_FALSE(display.isRemovalPending());

  expectRemove(42, 7);
}

TEST_F_S(UsesDefaultName) {
  display_device::MacVirtualDisplay display {m_vd_api, m_layer, TEST_TIMINGS};
  EXPECT_CALL(*m_layer, createDisplaySleepAssertion(_)).WillOnce(Return(7));
  EXPECT_CALL(*m_vd_api, createDisplay(Field(&display_device::MacVirtualDisplayParams::m_name, "Virtual Display"))).WillOnce(Return(42));
  EXPECT_EQ(display.createDisplay({.m_resolution = {1920, 1080}, .m_refresh_rate = 60.0}), display_device::VirtualDisplayStatus::Ok);
  expectRemove(42, 7);
}

TEST_F_S(FailureReleasesAssertion) {
  display_device::MacVirtualDisplay display {m_vd_api, m_layer, TEST_TIMINGS};
  InSequence sequence;
  EXPECT_CALL(*m_layer, createDisplaySleepAssertion(_)).WillOnce(Return(7));
  EXPECT_CALL(*m_vd_api, createDisplay(_)).WillOnce(Return(std::nullopt));
  EXPECT_CALL(*m_layer, releasePowerAssertion(7)).WillOnce(Return(true));

  EXPECT_EQ(display.createDisplay(m_spec), display_device::VirtualDisplayStatus::Failed);
  EXPECT_FALSE(display.getDisplayName().has_value());
}

TEST_F_S(ReusesMatchingDisplay) {
  display_device::MacVirtualDisplay display {m_vd_api, m_layer, TEST_TIMINGS};
  expectCreate(42, 7);
  EXPECT_EQ(display.createDisplay(m_spec), display_device::VirtualDisplayStatus::Ok);
  EXPECT_EQ(display.createDisplay(m_spec), display_device::VirtualDisplayStatus::Ok);
  EXPECT_EQ(display.getDisplayName(), std::optional<std::string> {"42"});
  expectRemove(42, 7);
}

TEST_F_S(ReplacesDisplayAtAnotherMode) {
  display_device::MacVirtualDisplay display {m_vd_api, m_layer, TEST_TIMINGS};
  expectCreate(42, 7);
  EXPECT_EQ(display.createDisplay(m_spec), display_device::VirtualDisplayStatus::Ok);

  {
    // The old display is gone before the new one is created.
    InSequence sequence;
    EXPECT_CALL(*m_vd_api, removeDisplay(42));
    EXPECT_CALL(*m_layer, releasePowerAssertion(7)).WillOnce(Return(true));
    EXPECT_CALL(*m_layer, createDisplaySleepAssertion(_)).WillOnce(Return(8));
    EXPECT_CALL(*m_vd_api, createDisplay(Field(&display_device::MacVirtualDisplayParams::m_width, 2560))).WillOnce(Return(43));
  }
  EXPECT_EQ(display.createDisplay({.m_resolution = {2560, 1440}, .m_refresh_rate = 60.0, .m_name = "Test"}), display_device::VirtualDisplayStatus::Ok);
  EXPECT_EQ(display.getDisplayName(), std::optional<std::string> {"43"});
  expectRemove(43, 8);
}

TEST_F_S(RemovesInBackground) {
  display_device::MacVirtualDisplay display {m_vd_api, m_layer, TEST_TIMINGS};
  expectCreate(42, 7);
  EXPECT_EQ(display.createDisplay(m_spec), display_device::VirtualDisplayStatus::Ok);

  expectRemove(42, 7);
  display.removeDisplay();
  EXPECT_FALSE(display.getDisplayName().has_value());
  EXPECT_FALSE(display.isRemovalPending());
  EXPECT_TRUE(eventually([this]() {
    return m_removed == 1;
  }));
}

TEST_F_S(RemoveWithoutDisplayDoesNothing) {
  display_device::MacVirtualDisplay display {m_vd_api, m_layer, TEST_TIMINGS};
  display.removeDisplay();
  EXPECT_FALSE(display.isRemovalPending());
  EXPECT_FALSE(display.getDisplayName().has_value());
}

TEST_F_S(DefersRemovalUntilUnlocked) {
  display_device::MacVirtualDisplay display {m_vd_api, m_layer, TEST_TIMINGS};
  expectCreate(42, 7);
  EXPECT_EQ(display.createDisplay(m_spec), display_device::VirtualDisplayStatus::Ok);

  // The Mac may sleep while it waits, so the assertion goes right away.
  m_locked = true;
  EXPECT_CALL(*m_layer, releasePowerAssertion(7)).WillOnce(Return(true));
  display.removeDisplay();
  EXPECT_TRUE(display.isRemovalPending());
  EXPECT_FALSE(display.getDisplayName().has_value());
  std::this_thread::sleep_for(100ms);
  EXPECT_EQ(m_removed, 0);

  // Asleep after the unlock still waits.
  m_locked = false;
  m_asleep = true;
  std::this_thread::sleep_for(100ms);
  EXPECT_EQ(m_removed, 0);

  EXPECT_CALL(*m_vd_api, removeDisplay(42)).WillOnce(Invoke([this](auto) {
    ++m_removed;
  }));
  const auto awake {std::chrono::steady_clock::now()};
  m_asleep = false;
  EXPECT_TRUE(eventually([this]() {
    return m_removed == 1;
  }));
  EXPECT_GE(std::chrono::steady_clock::now() - awake, TEST_TIMINGS.m_after_unlock_delay);
  EXPECT_FALSE(display.isRemovalPending());
}

TEST_F_S(KeepsPendingDisplayForMatchingSpec) {
  display_device::MacVirtualDisplay display {m_vd_api, m_layer, TEST_TIMINGS};
  expectCreate(42, 7);
  EXPECT_EQ(display.createDisplay(m_spec), display_device::VirtualDisplayStatus::Ok);

  m_locked = true;
  EXPECT_CALL(*m_layer, releasePowerAssertion(7)).WillOnce(Return(true));
  display.removeDisplay();
  ASSERT_TRUE(display.isRemovalPending());

  // Unlocked again before the removal ran, e.g. the client reconnected.
  m_locked = false;
  EXPECT_CALL(*m_layer, createDisplaySleepAssertion(_)).WillOnce(Return(8));
  EXPECT_EQ(display.createDisplay(m_spec), display_device::VirtualDisplayStatus::Ok);
  EXPECT_FALSE(display.isRemovalPending());
  EXPECT_EQ(display.getDisplayName(), std::optional<std::string> {"42"});
  std::this_thread::sleep_for(100ms);
  EXPECT_EQ(m_removed, 0);

  expectRemove(42, 8);
}

TEST_F_S(DestructorRemovesPendingDisplay) {
  EXPECT_CALL(*m_vd_api, removeDisplay(42)).WillOnce(Invoke([this](auto) {
    ++m_removed;
  }));
  {
    display_device::MacVirtualDisplay display {m_vd_api, m_layer, TEST_TIMINGS};
    expectCreate(42, 7);
    EXPECT_EQ(display.createDisplay(m_spec), display_device::VirtualDisplayStatus::Ok);
    m_locked = true;
    EXPECT_CALL(*m_layer, releasePowerAssertion(7)).WillOnce(Return(true));
    display.removeDisplay();
  }
  EXPECT_EQ(m_removed, 1);
}
