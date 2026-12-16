#pragma once

#ifndef WebControl_h
#define WebControl_h

#include "configs.h"

#ifdef MARAUDER_WEB_CONTROL

#include <Arduino.h>

// Single-radio Web UI control layer for headless ESP32 DevKit V1 builds.
//
// Idle state: the ESP32 broadcasts the control AP and serves the Web UI.
// Radio tool state: the control AP is shut down completely, the existing
// Marauder CLI command runs for the user-selected number of seconds, then
// the tool is stopped and the control AP is restored.
class WebControl {
  public:
    void setup();
    void main(uint32_t currentTime);
    bool apActive() const { return ap_active; }
    bool toolRunning() const { return state == STATE_RUNNING; }

  private:
    enum State : uint8_t {
      STATE_IDLE = 0,
      STATE_PENDING,
      STATE_RUNNING
    };

    State state = STATE_IDLE;
    bool routes_registered = false;
    bool ap_active = false;

    String pending_command;
    uint32_t pending_seconds = 30;
    bool pending_radio = false;
    uint32_t pending_execute_at = 0;
    bool pending_reboot = false;

    String running_command;
    uint32_t running_started_at = 0;
    uint32_t running_deadline = 0;
    uint32_t running_seconds = 0;
    uint32_t not_scanning_since = 0;

    String last_command;
    String last_result = "Siap";

    static constexpr uint8_t EVENT_COUNT = 24;
    String events[EVENT_COUNT];
    uint8_t event_head = 0;
    uint8_t event_size = 0;

    uint32_t last_ap_check = 0;
    uint32_t boot_pressed_since = 0;
    bool boot_stop_latched = false;

    void registerRoutes();
    bool startAP();
    void stopAPForTool();
    void addEvent(const String& message);
    bool queueCommand(const String& command, uint32_t seconds, String& error, bool& radio_out);
    void executePending(uint32_t currentTime);
    void executeInstant(const String& command, uint32_t seconds);
    void startRadioCommand(const String& command, uint32_t seconds);
    void stopTool(const char* reason);
    void normalizeIdleRadioFlags();
    String stateJson();
};

extern WebControl web_control_obj;

#endif // MARAUDER_WEB_CONTROL
#endif // WebControl_h
