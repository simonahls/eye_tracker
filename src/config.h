#pragma once

// ================= Feature toggles (0 = off, 1 = on) =================
#define F_ALT_WARP 1        // Hold ALT to move cursor to gaze (with smoothing)
#define F_ALT_SPACE_CLICK 1 // ALT + SPACE = left click
#define F_GAZE_SCROLL 1     // Hold CTRL to scroll based on vertical gaze
#define F_VSCODE_PEEK 1     // CAPSLOCK triggers Ctrl+K, Ctrl+I at gaze
#define F_CALIBRATION 1     // F9 runs lightweight in-app calibration; F10 clears
#define F_BLINK_CLICK 1     // Right-eye blink => left click (requires ALT below)
#define F_ONEEURO_FILTER 1  // 1-Euro filter + deadzone + maxstep for stability

// Blink behavior
#define BLINK_REQUIRES_ALT 1 // 1 = blink click only when ALT is held
#define BLINK_MIN_MS 80
#define BLINK_MAX_MS 270
#define BLINK_REFRACT_MS 600

// ALT warp behavior
#define ALT_EDGE_SNAP 1 // 1 = instant snap on ALT press edge
#define ALT_ALPHA 0.90  // smoothing factor while holding ALT (0..1)

// Scroll behavior
#define SCROLL_DEBOUNCE_MS 16
#define SCROLL_DEADZONE_NORM 0.08
#define SCROLL_GAIN 240.0

// 1-Euro filter params (used if F_ONEEURO_FILTER)
#define FILTER_MINCUTOFF 0.70 // higher = snappier, less smoothing
#define FILTER_BETA 0.50      // responsiveness to speed
#define FILTER_DCUTOFF 1.20   // derivative cutoff

// Jitter guards (pixels) used with 1-Euro filter
#define DEADZONE_PX 6
#define MAXSTEP_PX 120

// Overlay window (calibration)
#define OVERLAY_SIZE_PX 40
#define OVERLAY_COLOR_R 255
#define OVERLAY_COLOR_G 50
#define OVERLAY_COLOR_B 50
