cmake_minimum_required(VERSION 3.16)

# Firmware version: the nearest fw-v* tag, otherwise the commit hash. Other tags in the repo are ignored.
execute_process(COMMAND git describe --always --dirty --match "fw-v*"
                WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}
                OUTPUT_VARIABLE PROJECT_VER
                OUTPUT_STRIP_TRAILING_WHITESPACE
                ERROR_QUIET)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(polydye)
