#pragma once

// system includes
#include <gmock/gmock.h>

// local includes
#include "display_device/macos/virtual_display_api_interface.h"

namespace display_device {
  class MockMacVirtualDisplayApi: public MacVirtualDisplayApiInterface {
  public:
    MOCK_METHOD(bool, isSessionLocked, (), (const, override));
    MOCK_METHOD(bool, areDisplaysAsleep, (), (const, override));
    MOCK_METHOD(std::optional<MacDisplayId>, createDisplay, (const MacVirtualDisplayParams &), (override));
    MOCK_METHOD(void, removeDisplay, (MacDisplayId), (override));
  };
}  // namespace display_device
