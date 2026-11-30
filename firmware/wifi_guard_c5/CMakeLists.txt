cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# Reported as firmware_version in the boot message (esp_app_desc). Bump per phase/release.
set(PROJECT_VER "0.1.0-phase1")
project(wifi_guard_c5)
