#pragma once

#ifndef WebControl_h
#define WebControl_h

#include "configs.h"

#ifdef MARAUDER_WEB_CONTROL

#include <Arduino.h>

// Single-radio Web UI control layer for ESP32 DevKit V1 builds.
//
// Idle state: the ESP32 broadcasts the control AP and serves the Web UI.
// Radio tool state: the control AP is shut down completely, the existing
// Marauder CLI command runs for the user-selected number of seconds, then
// the tool is stopped and the control AP is restored.
//
// The optional MARAUDER_WEB_OLED_JOYSTICK build adds a local SSD1306 OLED
// (I2C SDA=GPIO21, SCL=GPIO22, address 0x3C) and an analog joystick
// (VRX=GPIO34, VRY=GPIO35, SW=GPIO32 active LOW). The normal build does not
// require that hardware or its libraries at runtime.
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
    String finish_result_override;

    // Reliable active AP scan (Web UI "Scan AP"). This is separate from
    // Marauder's promiscuous scanall, which remains available for stations.
    bool active_ap_scan = false;
    bool active_scan_in_progress = false;
    uint8_t active_scan_consecutive_failures = 0;
    uint16_t active_scan_rounds = 0;
    uint32_t active_scan_next_at = 0;
    int last_active_scan_count = -1;
    uint32_t beacon_tx_ok_at_start = 0;
    uint32_t beacon_tx_fail_at_start = 0;

    String last_command;
    String last_result = "Siap";

    static constexpr uint8_t EVENT_COUNT = 28;
    String events[EVENT_COUNT];
    uint8_t event_head = 0;
    uint8_t event_size = 0;

    uint32_t last_ap_check = 0;
    uint32_t boot_pressed_since = 0;
    bool boot_stop_latched = false;

    // OLED + joystick UI state. Kept primitive so the normal build does not
    // need the OLED libraries in this header.
    bool oled_ready = false;
    uint8_t menu_page = 0;       // 0=main, 1=AP list, 2=info, 3=reboot confirm
    uint8_t menu_index = 0;
    int ap_cursor = 0;
    uint32_t last_oled_draw = 0;
    bool oled_dirty = true;
    int8_t joy_dir = 0;          // 1=up 2=down 3=left 4=right
    uint32_t joy_next_repeat = 0;
    uint32_t joy_sw_pressed_since = 0;
    bool joy_sw_latched = false;
    // Joystick-absent protection: GPIO34/35 have no internal pull resistors,
    // so a missing joystick can float. Axes are only enabled after a stable
    // centre is observed, and a direction must stay stable before it acts.
    bool joy_enabled = false;
    int joy_center_x = 2048;
    int joy_center_y = 2048;
    uint32_t joy_last_sample = 0;
    uint32_t joy_stable_since = 0;
    int joy_last_x = 2048;
    int joy_last_y = 2048;
    int8_t joy_candidate_dir = 0;
    uint32_t joy_candidate_since = 0;
    int joy_candidate_min = 0;
    int joy_candidate_max = 0;
    bool joy_candidate_triggered = false;

    void registerRoutes();
    bool startAP();
    void stopAPForTool(bool deinit_driver);
    void detachControlApOnly();
    void addEvent(const String& message);
    bool queueCommand(const String& command, uint32_t seconds, String& error, bool& radio_out);
    void executePending(uint32_t currentTime);
    void executeInstant(const String& command, uint32_t seconds);
    void startRadioCommand(const String& command, uint32_t seconds);
    void startActiveApScan(uint32_t seconds);
    void pollActiveApScan(uint32_t currentTime);
    bool mergeAccessPointsFromActiveScan(int found);
    void sortAccessPointsByRssi();
    void finishActiveApScanAtDeadline(uint32_t currentTime);
    void prepareMarauderWifiStack();
    void stopTool(const char* reason);
    void normalizeIdleRadioFlags();
    void updateLeds(uint32_t currentTime);
    String stateJson();

    void setupLocalUi();
    void mainLocalUi(uint32_t currentTime);
    void drawLocalUi(uint32_t currentTime, bool force = false);
    void localUiDirection(int8_t dir);
    void localUiClick();
    void localUiLongPress();
};

extern WebControl web_control_obj;

#endif // MARAUDER_WEB_CONTROL
#endif // WebControl_h
