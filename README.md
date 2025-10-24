# Tobii Eye Tracker Control Experiment

This is a small side project I wrote while experimenting with the **Tobii Stream Engine API** in C++.  
It connects to a Tobii eye tracker and uses the live gaze data to move the mouse cursor, click, or trigger other desktop actions.

## Description

The program subscribes to Tobii gaze point data and (optionally) gaze origin data.  
From this it can:

- Move the mouse cursor toward where you are looking.  
- Detect right-eye blinks and translate them into left mouse clicks.  
- Run a simple on-screen calibration routine.  
- Apply a light smoothing filter (1-Euro filter) for more stable movement.  
- Support a few optional hotkeys (defined in `config.h`), for example:
  - **Alt** – enable gaze-based cursor movement.  
  - **Alt + Space** – click at the current gaze position.  
  - **F9 / F10** – run or clear calibration.  

All optional features are controlled through `#define` flags in `config.h`.

## Files

- **main.cpp** – main program (the file shown above)  
- **config.h** – compile-time options such as filter settings and feature flags  
- **thirdparty/tobii/** – Tobii SDK headers (not included here)

## Requirements

- Windows (uses `windows.h` and `SendInput`)  
- Tobii Stream Engine SDK  
- A connected Tobii eye tracker  
- C++17 compiler (tested with MSVC)

## How it works

1. The program initializes the Tobii API and enumerates connected devices.  
2. It subscribes to gaze data callbacks.  
3. Each gaze sample updates a shared `GazeState` structure.  
4. The main loop converts normalized gaze coordinates (0 – 1) to screen pixels.  
5. Depending on the active flags or held keys, it moves the mouse, clicks, or scrolls.

Calibration (when enabled) shows small dots on the screen and computes a linear mapping
between raw gaze coordinates and actual screen positions.

## Purpose

This was built as a **learning and exploration project** to understand real-time data handling,
multi-threading, input synthesis, and SDK integration in C++.

It’s not meant as a finished application — just an experiment that demonstrates using
eye-tracking data to control the desktop.
