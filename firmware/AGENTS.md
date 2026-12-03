# Application context

<!-- CODECRAFT_APPLICATION_START -->
Generated from project.yaml. Run `codecraft lock-project .` after reviewing changes.

## Project

Name: PaperCrate

Purpose: E-ink desktop music frame &amp; personal record shelf for reTerminal Sticky synced over Wi-Fi with NetEase Cloud Music on macOS

Device: reterminal-sticky; Target: esp-idf/reterminal-sticky; example: epd&#95;hello.

## Target users

- Desktop music listeners using NetEase Cloud Music on macOS
- reTerminal Sticky owners

## Scenarios

- USB-C powered always-on desktop music frame with automatic landscape-to-play and portrait-to-pause posture control
- Touch horizontal swipe and physical tilt browsing of personal record shelf (/album/sublist) and recent listening (/record/recent/album) with 2-second dwell auto-play
- Hybrid 1-bit fast refresh while browsing and 4-level grayscale full refresh when settled

## Bill of materials

- {"item":"Seeed Studio reTerminal Sticky (ESP32-S3, 3.97-inch e-paper, GT911 touch, LSM6DS3TR-C IMU)","quantity":1,"source":"devices/reterminal-sticky/AGENTS.md"}
- {"item":"USB-C power and data cable","quantity":1,"source":null}
- {"item":"MacBook running NetEase Cloud Music desktop client","quantity":1,"source":null}

Missing hardware facts and physical compatibility remain unknown.
<!-- CODECRAFT_APPLICATION_END -->

Read docs/development/application-workflow.md and the selected Device entry. Builds never flash. Device writes require explicit authorization and an identified device. Preserve sourced hardware facts and custom rules.
