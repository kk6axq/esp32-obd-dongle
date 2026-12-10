# SPDX-License-Identifier: MIT
cmake_minimum_required(VERSION 3.16)

# Fixed here rather than derived from `git describe`, so that a source
# archive without git metadata builds the same way as a checkout.
set(PROJECT_VER "0.1.0")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(obd-scanner)
