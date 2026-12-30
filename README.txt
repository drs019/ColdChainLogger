Cold-Chain Temperature Logger - files
=====================================

Cold_Chain_Logger_Project_Report.pdf
    The project report.

Cold_Chain_Logger_Project_Report.docx
    Editable Word version. In Word, press Ctrl+A and F9 to refresh fields
    if the document is edited later.

ColdChainLogger.ino
    The original ESP32 firmware.
    Board package: esp32 by Espressif Systems, version 3.3.13.
    Libraries: OneWire 2.3.8, DallasTemperature 4.1.0 and RTClib 2.1.4.
    Wi-Fi network: coldlogger   (password: logger123)
    Dashboard password: cold1234
    The code is for a buzzer module marked "High level". For one marked
    "Low level", swap HIGH and LOW at the BUZZER_ON and BUZZER_OFF settings.
    Each deployment is saved to its own log0001.csv, log0002.csv, etc.
    The calibration correction starts at -0.2 C (the author's reported
    ice-water check) and can be changed between deployments.

simulated_24h_log.csv
    Original firmware log from the simulated 24-hour run in Section 6.3.
    These are simulated readings, not measurements from the device.
    This original record is separate from the Medicine-mode validation records.

sim_dashboard.png
    Figure 8: dashboard during the original simulated run.

medicine_data (folder)
    These Medicine-mode validation records were run in software on the
    simulated board, not on the physical device (see Section 6.5 of the
    report). They are separate from the tests in Sections 6.3 and 6.4.

    medicine_mode_log.csv       24-hour Medicine-mode temperature record.
    medicine_mode_profile.png   Figure 11, plotted from the supplied CSV.
    alarm_test.csv              Two separated warm excursions.
    sensor_fault_test.csv       Disconnect, two ERR rows, recovery.
    sd_card_test.csv            Card removal, two missed samples, recovery.
    power_interruption_test.csv 218-second interruption; automatic restart.
    scenario_events.csv         Recorded states (including alarm, sensor,
                               storage and counters) at interventions, with
                               Unix and IST timestamps.

    All five temperature logs retain the normal eight-field device CSV format.
    The separate event file captures transitions the firmware's temperature
    CSV cannot represent, e.g. the Silence command. The SD gap (180 s) and
    power gap (236 s between recorded rows) belong to separate test runs.


tests (folder)
    Original Section 6.3 and 6.4 tests: 114 firmware checks and 36 dashboard
    checks described in the report. Run ./run_tests.sh on Linux; g++ and
    Python 3 are required, plus Playwright with Chromium for dashboard tests.

pcb (folder)
    Proposed carrier board (revision C): designed, not manufactured or tested.
    carrier_board.kicad_pcb         Board file (KiCad 7 or later)
    carrier_board.kicad_pro         Project settings
    carrier_board_connections.csv   Pin connection list
    carrier_board_layout.png        Board layout (Figure 12)
    carrier_board_drc.txt           KiCad 7.0.11 DRC: 0 violations
    design_board.py                 Script that produced the board file
    Before manufacture, check the clock-module pin order and module dimensions
    against the actual parts.
