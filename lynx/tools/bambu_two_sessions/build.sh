#!/bin/sh
# Standalone build; not part of the app's CMake build.
set -e
cd "$(dirname "$0")"
g++ -std=c++17 -O1 -g -Wall -Wextra -o bambu_two_sessions bambu_two_sessions.cpp -ldl -lpthread
