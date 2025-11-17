/**
 * Marlin 3D Printer Firmware
 * Copyright (c) 2020 MarlinFirmware [https://github.com/MarlinFirmware/Marlin]
 *
 * Based on Sprinter and grbl.
 * Copyright (c) 2011 Camiel Gubbels / Erik van der Zalm
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 *
 */

/**
 * feature/runout.cpp - Runout sensor support
 */

#include "../inc/MarlinConfigPre.h"

#if HAS_FILAMENT_SENSOR

#include "runout.h"

#include <cstdio>

FilamentMonitor runout;

bool FilamentMonitorBase::enabled = true,
     FilamentMonitorBase::filament_ran_out;  // = false

#if ENABLED(HOST_ACTION_COMMANDS)
  bool FilamentMonitorBase::host_handling; // = false
#endif

#if ENABLED(TOOLCHANGE_MIGRATION_FEATURE)
  //#define DEBUG_TOOLCHANGE_MIGRATION_FEATURE
  #include "../module/tool_change.h"
#endif

/**
 * Called by FilamentSensorSwitch::run when filament is detected.
 * Called by FilamentSensorEncoder::block_completed when motion is detected.
 */
void FilamentSensorBase::filament_present(const uint8_t extruder) {
  runout.filament_present(extruder); // calls response.filament_present(extruder)
}

#if HAS_FILAMENT_RUNOUT_DISTANCE
  float RunoutResponseDelayed::runout_distance_mm = FILAMENT_RUNOUT_DISTANCE_MM;
  volatile float RunoutResponseDelayed::runout_mm_countdown[EXTRUDERS];
  #if ENABLED(FILAMENT_MOTION_SENSOR)
    uint8_t FilamentSensorEncoder::motion_detected;
  #endif
#else
  int8_t RunoutResponseDebounced::runout_count; // = 0
#endif

//
// Filament Runout event handler
//
#include "../MarlinCore.h"
#include "../gcode/gcode.h"
#include "../gcode/queue.h"
#include "../module/temperature.h"

#if ENABLED(ADVANCED_PAUSE_FEATURE)
  #include "../module/motion.h"
  #include "../module/planner.h"
  #include "pause.h"
#endif

#if HAS_LCD_MENU
  #include "../lcd/ultralcd.h"
#endif

#if ENABLED(HOST_ACTION_COMMANDS)
  #include "host_actions.h"
#endif

#if ENABLED(EXTENSIBLE_UI)
  #include "../lcd/extui/ui_api.h"
#endif

#if HAS_RESUME_CONTINUE
  extern bool wait_for_user, wait_for_user_beep;
#endif

#if ENABLED(ADVANCED_PAUSE_FEATURE) && HAS_RESUME_CONTINUE
  #if HAS_LCD_MENU
    extern PauseMenuResponse pause_menu_response;
    extern PauseMode pause_mode;
  #endif

  PGMSTR(CR30_RUNOUT_PROMPT_LOAD,      "Druk op de knop na filament laden");
  PGMSTR(CR30_RUNOUT_PROMPT_HEAT,      "Wacht op de temperatuur...");
  PGMSTR(CR30_RUNOUT_PROMPT_NO_TARGET, "Geen doeltemperatuur gevonden");
  PGMSTR(CR30_RUNOUT_PROMPT_EXTRUDE,   "Zie je extrusie? Druk knop voor JA");
  PGMSTR(CR30_RUNOUT_PROMPT_RESUME,    "Print wordt hervat...");

  // Z component is ignored for the belt axis; we only override X/Y when parking.
  static constexpr xyz_pos_t   CR30_RUNOUT_PARK_POINT   = { X_MIN_POS, Y_MIN_POS + 150, 0 };
  static constexpr float       CR30_RUNOUT_UNLOAD_MM    = -850.0f;
  static constexpr feedRate_t  CR30_RUNOUT_FEEDRATE     = 25.0f;
  static constexpr float       CR30_RUNOUT_PURGE_STEP   = 5.0f;
  static constexpr feedRate_t  CR30_RUNOUT_PURGE_FEED   = 3.0f;
  static constexpr millis_t    CR30_RUNOUT_PURGE_PERIOD = 3000UL;
  static constexpr int16_t     CR30_RUNOUT_STANDBY_TEMP = 150;
  #if ENABLED(PREVENT_LENGTHY_EXTRUDE)
    static constexpr float     CR30_RUNOUT_MAX_CHUNK    = float(EXTRUDE_MAXLENGTH) - 5.0f;
  #else
    static constexpr float     CR30_RUNOUT_MAX_CHUNK    = 500.0f;
  #endif
  #ifdef FILAMENT_CHANGE_ALERT_BEEPS
    static constexpr int8_t CR30_RUNOUT_BEEP_COUNT = FILAMENT_CHANGE_ALERT_BEEPS;
  #else
    static constexpr int8_t CR30_RUNOUT_BEEP_COUNT = 5;
  #endif

  #if ENABLED(HOST_KEEPALIVE_FEATURE)
    static uint8_t cr30_saved_keepalive_interval = DEFAULT_KEEPALIVE_INTERVAL;
    static bool cr30_keepalive_muted;

    static inline void cr30_mute_keepalive() {
      if (cr30_keepalive_muted) return;
      cr30_saved_keepalive_interval = GcodeSuite::host_keepalive_interval;
      GcodeSuite::host_keepalive_interval = 0;
      cr30_keepalive_muted = true;
    }

    static inline void cr30_restore_keepalive() {
      if (!cr30_keepalive_muted) return;
      GcodeSuite::host_keepalive_interval = cr30_saved_keepalive_interval;
      cr30_keepalive_muted = false;
    }
  #else
    static inline void cr30_mute_keepalive() {}
    static inline void cr30_restore_keepalive() {}
  #endif

  static inline void cr30_move_to_park() {
    const feedRate_t xy_feed = feedRate_t(NOZZLE_PARK_XY_FEEDRATE);
    xyz_pos_t park_target = current_position;
    park_target.x = CR30_RUNOUT_PARK_POINT.x;
    park_target.y = CR30_RUNOUT_PARK_POINT.y;
    planner.synchronize();
    do_blocking_move_to_xy(park_target, xy_feed);
  }

  static void cr30_chunked_e_move(const float length, const feedRate_t feed) {
    if (length == 0) return;
    planner.synchronize();
    const float dir = length > 0 ? 1.0f : -1.0f;
    float remaining = ABS(length);
    const float chunk = _MAX(5.0f, ABS(CR30_RUNOUT_MAX_CHUNK));
    while (remaining > 0.0f) {
      const float step = _MIN(remaining, chunk);
      unscaled_e_move(step * dir, feed);
      remaining -= step;
    }
  }

  static inline void cr30_retract_filament() {
    cr30_chunked_e_move(CR30_RUNOUT_UNLOAD_MM, CR30_RUNOUT_FEEDRATE);
  }

  static inline void cr30_show_status(PGM_P msg) {
    #if HAS_LCD_MENU
      LCD_MESSAGEPGM_P(msg);
    #endif
    SERIAL_ECHO_START();
    serialprintPGM(msg);
    SERIAL_EOL();
  }

  static void cr30_wait_for_extrusion_confirm() {
    cr30_show_status(CR30_RUNOUT_PROMPT_EXTRUDE);
    wait_for_user = true;
    wait_for_user_beep = true;
    millis_t next_purge = millis();
    while (wait_for_user) {
      if (ELAPSED(millis(), next_purge)) {
        unscaled_e_move(CR30_RUNOUT_PURGE_STEP, CR30_RUNOUT_PURGE_FEED);
        next_purge = millis() + CR30_RUNOUT_PURGE_PERIOD;
      }
      idle_no_sleep();
    }
    wait_for_user_beep = false;
    TERN_(HAS_LCD_MENU, ui.reset_status());
  }

  static void cr30_handle_firmware_runout() {
    const float prev_hotend_target = TERN(HAS_HOTEND, thermalManager.degTargetHotend(active_extruder), 0);
    #if HAS_LCD_MENU
      const PauseMode saved_pause_mode = pause_mode;
    #endif

    #if HAS_HOTEND
      const int16_t standby_target = prev_hotend_target > 0 ? _MIN(prev_hotend_target, CR30_RUNOUT_STANDBY_TEMP) : 0;
      if (standby_target > 0)
        thermalManager.setTargetHotend(standby_target, active_extruder);
    #endif

    if (!pause_print(0, CR30_RUNOUT_PARK_POINT, 0, true)) {
      #if HAS_LCD_MENU
        pause_mode = saved_pause_mode;
      #endif
      cr30_enqueue_basic_runout_script(prev_hotend_target);
      return;
    }

    #if HAS_LCD_MENU
      pause_mode = PAUSE_MODE_CHANGE_FILAMENT;
    #endif

    cr30_move_to_park();
    cr30_retract_filament();
    cr30_mute_keepalive();

    cr30_show_status(CR30_RUNOUT_PROMPT_LOAD);
    wait_for_confirmation(true, CR30_RUNOUT_BEEP_COUNT);

    if (prev_hotend_target > 0) {
      cr30_show_status(CR30_RUNOUT_PROMPT_HEAT);
      thermalManager.setTargetHotend(prev_hotend_target, active_extruder);
      thermalManager.wait_for_hotend(active_extruder);
    }
    else
      cr30_show_status(CR30_RUNOUT_PROMPT_NO_TARGET);

    cr30_wait_for_extrusion_confirm();
    cr30_show_status(CR30_RUNOUT_PROMPT_RESUME);

    #if HAS_LCD_MENU
      pause_menu_response = PAUSE_RESPONSE_RESUME_PRINT;
      pause_mode = saved_pause_mode;
    #endif
    resume_print(0, 0, 0, CR30_RUNOUT_BEEP_COUNT, prev_hotend_target);
    cr30_restore_keepalive();
  }

#endif

static void cr30_enqueue_basic_runout_script(const float prev_hotend_target) {
  queue.enqueue_now_P(PSTR("G0 X0 Y150"));
  queue.enqueue_now_P(PSTR("G91"));
  queue.enqueue_now_P(PSTR("G1 E-850 F3000"));
  queue.enqueue_now_P(PSTR("G90"));
  queue.enqueue_now_P(PSTR("M104 S0"));
  queue.enqueue_now_P(PSTR("M117 Druk op de knop na filament laden"));
  queue.enqueue_now_P(PSTR("M300 S1000 P200"));
  TERN_(HAS_RESUME_CONTINUE, wait_for_user_beep = true);
  queue.enqueue_now_P(PSTR("M0 Druk knop na filament laden"));
  queue.enqueue_now_P(PSTR("M117 Wacht op de temperatuur..."));
  if (prev_hotend_target > 0) {
    char heat_cmd[32];
    sprintf_P(heat_cmd, PSTR("M109 S%.1f"), prev_hotend_target);
    queue.enqueue_one_now(heat_cmd);
  }
  else
    queue.enqueue_now_P(PSTR("M117 Geen doeltemperatuur gevonden"));
  queue.enqueue_now_P(PSTR("M300 S800 P300"));
  TERN_(HAS_RESUME_CONTINUE, wait_for_user_beep = true);
  queue.enqueue_now_P(PSTR("M0 Zie je extrusie? Druk knop voor JA"));
  queue.enqueue_now_P(PSTR("M117 Print wordt hervat..."));
}

void event_filament_runout() {

  if (TERN0(ADVANCED_PAUSE_FEATURE, did_pause_print)) return;  // Action already in progress. Purge triggered repeated runout.

  #if ENABLED(TOOLCHANGE_MIGRATION_FEATURE)
    if (migration.in_progress) {
      #if ENABLED(DEBUG_TOOLCHANGE_MIGRATION_FEATURE)
        SERIAL_ECHOLN("Migratie is al bezig");
      #endif
      return;  // Action already in progress. Purge triggered repeated runout.
    }
    if (migration.automode) {
      #if ENABLED(DEBUG_TOOLCHANGE_MIGRATION_FEATURE)
        SERIAL_ECHOLN("Migratie wordt gestart");
      #endif
      if (extruder_migration()) return;
    }
  #endif

  TERN_(EXTENSIBLE_UI, ExtUI::onFilamentRunout(ExtUI::getActiveTool()));

  SERIAL_ECHOLNPGM("M600 Filament runout detected");

  const bool run_runout_script = !runout.host_handling;

  #if EITHER(HOST_PROMPT_SUPPORT, HOST_ACTION_COMMANDS)
    if (!run_runout_script) {
      const char tool = '0'
        #if NUM_RUNOUT_SENSORS > 1
          + active_extruder
        #endif
      ;

      //action:out_of_filament
      #if ENABLED(HOST_PROMPT_SUPPORT)
        host_action_prompt_begin(PROMPT_FILAMENT_RUNOUT, PSTR("FilamentOp T"), tool);
        host_action_prompt_show();
      #endif

      #if ENABLED(HOST_ACTION_COMMANDS)
        // Legacy Repetier command for use until newer version supports standard dialog
        // To be removed later when pause command also triggers dialog
        #ifdef ACTION_ON_FILAMENT_RUNOUT
          host_action(PSTR(ACTION_ON_FILAMENT_RUNOUT " T"), false);
          SERIAL_CHAR(tool);
          SERIAL_EOL();
        #endif

        host_action_pause(false);
        SERIAL_ECHOPGM(" " ACTION_REASON_ON_FILAMENT_RUNOUT " ");
        SERIAL_CHAR(tool);
        SERIAL_EOL();
      #endif // HOST_ACTION_COMMANDS
    }
  #endif // EITHER(HOST_PROMPT_SUPPORT, HOST_ACTION_COMMANDS)

  if (run_runout_script) {
    #if ENABLED(ADVANCED_PAUSE_FEATURE) && HAS_RESUME_CONTINUE
      cr30_handle_firmware_runout();
    #else
      const float prev_hotend_target = TERN(HAS_HOTEND, thermalManager.degTargetHotend(active_extruder), 0);
      queue.enqueue_now_P(PSTR("G0 X0 Y150"));
      queue.enqueue_now_P(PSTR("G91"));
      queue.enqueue_now_P(PSTR("G1 E-850 F3000"));
      queue.enqueue_now_P(PSTR("G90"));
      queue.enqueue_now_P(PSTR("M104 S0"));
      queue.enqueue_now_P(PSTR("M117 Druk op de knop na filament laden"));
      queue.enqueue_now_P(PSTR("M300 S1000 P200"));
      TERN_(HAS_RESUME_CONTINUE, wait_for_user_beep = true);
      queue.enqueue_now_P(PSTR("M0 Druk knop na filament laden"));
      queue.enqueue_now_P(PSTR("M117 Wacht op de temperatuur..."));
      if (prev_hotend_target > 0) {
        char heat_cmd[32];
        sprintf_P(heat_cmd, PSTR("M109 S%.1f"), prev_hotend_target);
        queue.enqueue_one_now(heat_cmd);
      }
      else
        queue.enqueue_now_P(PSTR("M117 Geen doeltemperatuur gevonden"));
      queue.enqueue_now_P(PSTR("M300 S800 P300"));
      TERN_(HAS_RESUME_CONTINUE, wait_for_user_beep = true);
      queue.enqueue_now_P(PSTR("M0 Zie je extrusie? Druk knop voor JA"));
      queue.enqueue_now_P(PSTR("M117 Print wordt hervat..."));
    #endif
  }
}

#endif // HAS_FILAMENT_SENSOR
