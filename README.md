# Cold-Chain Temperature Logger

By Dhruv Singal

A low-cost temperature logger and alarm for small shops that store medicines, vaccines or milk. If the fridge gets too warm or too cold, a buzzer sounds and the problem is saved in the log.

<img src="photo_logger.jpg" height="300" alt="The finished logger with its temperature probe"> <img src="photo_wiring.jpg" height="300" alt="The wiring inside the box, with each part labelled">

*The finished logger, and the wiring inside.*

## What it does

- Takes a reading every minute and saves it to a microSD card with the date and time
- Shows live readings on a phone through its own Wi-Fi, with no internet needed
- Sounds an alarm outside the safe range (2 to 8 °C for medicines, 0 to 4 °C for milk)
- Starts logging again by itself after a power cut
- Warns you if the sensor or SD card stops working
- Costs about ₹1,800 in parts

<img src="sim_dashboard.png" width="250" alt="The logger's dashboard on a phone, showing a temperature alert">

*The phone dashboard during a software test, showing an alert.*

## Built with

ESP32, DS18B20 temperature sensor, DS3231 clock, microSD card module, buzzer and a Li-Po battery

## Testing

- **Real device:** a functional test and an ice-water check of the sensor
- **Local vendor:** tried it, said it worked successfully and plans to keep using it
- **Software:** 24-hour runs and fault tests, such as power cuts and a missing SD card

## Setup

- Board: ESP32 Dev Module, using the esp32 board package by Espressif Systems, version 3.3.13
- Arduino libraries: OneWire 2.3.8, DallasTemperature 4.1.0 and RTClib 2.1.4
- The Wi-Fi and dashboard passwords are at the top of the code. Change both before real use.
- The code is for a buzzer module marked "High level". For a "Low level" one, swap HIGH and LOW at `BUZZER_ON` and `BUZZER_OFF`.
- To run the tests on Linux, use `sh run_tests.sh` in the `tests` folder. They need g++ and Python 3, plus Playwright with Chromium for the dashboard tests.

## Files

- [Project report (PDF)](Cold_Chain_Logger_Project_Report.pdf)
- [Editable Word version of the report](Cold_Chain_Logger_Project_Report.docx) (download it to open it, because GitHub can't preview Word files)
- [Code](ColdChainLogger.ino)
- `simulated_24h_log.csv`: log from the 24-hour software run (Section 6.3 of the report)
- `medicine_data`: logs from the Medicine-mode software tests (Section 6.5), covering a 24-hour run, alarms, a sensor fault, a removed SD card and a power cut
- `tests`: automatic tests for the code and dashboard
- `pcb`: circuit board design, not built yet. Check the pin order and sizes against the real parts before making it.
