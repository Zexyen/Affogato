/* DualSense and Switch Pro HD Rumble via dynamically loaded RenHDrum (v0.8.0+, MIT OR Apache-2.0).
 * Translates Switch nn::hid::VibrationValue {ampLow, freqLow, ampHigh, freqHigh} per actuator into
 * native DualSense / DualSense Edge haptics over USB (4-ch 48 kHz audio + speaker + reactive triggers)
 * and Bluetooth (combined HID report 0x36 with Opus speaker + triggers, or 0x32 fallback).
 * A Switch Pro gets them as its own rumble packets (report 0x10), sent through SDL.
 * Degrades cleanly to standard SDL3 rumble whenever the library is absent, ABI-incompatible, disabled,
 * or a controller's USB audio / BT HID endpoint is unavailable. */
#ifndef NNPAD_RENHDRUM_H
#define NNPAD_RENHDRUM_H

#include <stdint.h>
#include <SDL3/SDL.h>

void nnpad_rh_init(int quiet);
void nnpad_rh_shutdown(void);

/* Track / untrack a physical SDL gamepad. Other pads and virtual/Steam stand-in pads are ignored. */
void nnpad_rh_attach(SDL_JoystickID id, SDL_Gamepad *gp, SDL_Joystick *js, int wireless,
                     int rumble_on, int hd_on, float rumble_strength);
void nnpad_rh_detach(SDL_JoystickID id);

/* Apply live per-pad config changes (rumble, hd_rumble, rumble_strength 0..2). */
void nnpad_rh_set_pad_cfg(SDL_JoystickID id, int rumble_on, int hd_on, float rumble_strength);

/* Returns 1 while RenHDrum is actively driving this pad (caller skips SDL_RumbleGamepad / coalescer). */
int nnpad_rh_is_claimed(SDL_JoystickID id);

/* Push raw unscaled Switch HD Rumble sample for one actuator (dev: 0 = left, 1 = right).
 * Returns 1 if claimed and handled by RenHDrum, 0 if caller should fall back to standard rumble. */
int nnpad_rh_push(SDL_JoystickID id, int dev, float amp_low, float freq_low, float amp_high, float freq_high);

/* Immediately silence both actuators (focus loss, disconnect, player slot change). */
void nnpad_rh_silence(SDL_JoystickID id);

/* Feed L2/R2 trigger depths (0..255) and other-action-held flags from the SDL poll thread
 * for reactive adaptive triggers without calling SDL gamepad APIs from worker threads. */
void nnpad_rh_input_state(SDL_JoystickID id, uint8_t l2_depth, uint8_t r2_depth, int other_l, int other_r);

/* Periodic poll called from nnpad_poll (SDL thread): USB audio retry/health, BT fallback sync,
 * and reactive trigger stepping. */
void nnpad_rh_poll(void);

/* Diagnostics / self-test helpers. */
int nnpad_rh_loaded(void);
uint32_t nnpad_rh_version(void);
int nnpad_rh_selftest(void);

#endif
