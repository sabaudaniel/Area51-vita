// vita_rumble.hpp -- the motors of an external controller.
//
// Only a controller on port 1 that the firmware (or its plugin) lets us drive has them: a DualShock 3 or 4
// on a PS TV. The Vita has none, and ds4vita and ds3vita do not pass the call on: nothing happens there.
#pragma once

void vita_rumble_init( void );
void vita_rumble_set ( int small_motor, int large_motor );  // 0..255. Repeat it while it lasts: see RUMBLE_KEEP_US
void vita_rumble_stop( void );                              // from any thread
