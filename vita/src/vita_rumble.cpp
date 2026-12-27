// vita_rumble.cpp -- see vita_rumble.hpp.
#include "vita_rumble.hpp"
#include "vita_log.hpp"

#include <psp2/ctrl.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/power.h>
#include <string.h>

// A motor runs until it is told to stop. The game repeats its request every frame; when that ends
// (a level loads, a movie plays, the game hangs), the guard thread stops the motors after this long.
static const SceUInt64 RUMBLE_KEEP_US  = 250 * 1000;
static const SceUInt64 RUMBLE_RETRY_US = 5 * 1000 * 1000;   // after a refusal
static const int       GUARD_STEP_US   = 50 * 1000;

static SceUID    s_lock = -1;
static bool      s_guard;                   // the guard thread runs
static int       s_small, s_large;          // what the motors do now
static SceUInt64 s_last_set, s_retry_at;

static bool controller_connected( void )
{
    SceCtrlPortInfo info;
    memset( &info, 0, sizeof(info) );
    return sceCtrlGetControllerPortInfo( &info ) >= 0 && (info.port[1] & (SCE_CTRL_TYPE_DS3 | SCE_CTRL_TYPE_DS4));
}

static int drive( int small_motor, int large_motor )
{
    SceCtrlActuator a;
    memset( &a, 0, sizeof(a) );
    a.small = (unsigned char)small_motor;
    a.large = (unsigned char)large_motor;
    const int r = sceCtrlSetActuator( 1, &a );

    static int s_logged = 1, s_lines;
    if( r != s_logged && s_lines < 20 )
    {
        s_logged = r;
        s_lines++;
        vita_log( VB_INFO, "rumble: sceCtrlSetActuator returned 0x%08X", (unsigned)r );
    }
    return r;
}

// With the lock held.
static void stop_locked( void )
{
    if( !s_small && !s_large )
        return;
    if( drive( 0, 0 ) >= 0 || !controller_connected() )     // otherwise the next call tries again
        s_small = s_large = 0;
}

static int power_callback( int, int, int what, void* )
{
    // Sleep, wake-up and the PS button. Which of these an ordinary app gets is not documented
    // in full, so everything but the battery's own notices stops the motors.
    const int battery = SCE_POWER_CB_BATTERY_ONLINE | SCE_POWER_CB_LOW_BATTERY | SCE_POWER_CB_POWER_ONLINE;
    if( what & ~battery & ~0x7F )                           // the low 7 bits are the charge
        vita_rumble_stop();
    return 0;
}

static int guard_thread( SceSize, void* )
{
    const SceUID cb = sceKernelCreateCallback( "rumble_power", 0, power_callback, NULL );
    const int    r  = cb >= 0 ? scePowerRegisterCallback( cb ) : cb;
    if( r < 0 )
        vita_log( VB_INFO, "rumble: no power callback (0x%08X)", (unsigned)r );
    for( ;; )
    {
        sceKernelDelayThreadCB( GUARD_STEP_US );
        sceKernelLockMutex( s_lock, 1, NULL );
        if( (s_small || s_large) && sceKernelGetProcessTimeWide() - s_last_set > RUMBLE_KEEP_US )
            stop_locked();
        sceKernelUnlockMutex( s_lock, 1 );
    }
    return 0;
}

// With the lock held. Only once a controller took a command: a Vita without one gets no extra thread.
static bool start_guard( void )
{
    if( s_guard )
        return true;
    const SceUID t = sceKernelCreateThread( "vita_rumble", guard_thread, 70, 0x2000, 0, 0, NULL );
    s_guard = t >= 0 && sceKernelStartThread( t, 0, NULL ) >= 0;
    if( !s_guard )
        vita_log( VB_INFO, "rumble: guard thread not started (0x%08X): no rumble", (unsigned)t );
    return s_guard;
}

void vita_rumble_init( void )
{
    if( s_lock < 0 )
        s_lock = sceKernelCreateMutex( "vita_rumble", 0, 0, NULL );
}

void vita_rumble_set( int small_motor, int large_motor )
{
    if( s_lock < 0 )
        return;
    if( !small_motor && !large_motor )
    {
        vita_rumble_stop();
        return;
    }
    sceKernelLockMutex( s_lock, 1, NULL );
    const SceUInt64 now = sceKernelGetProcessTimeWide();
    s_last_set = now;
    if( (small_motor != s_small || large_motor != s_large) && now >= s_retry_at )
    {
        if( controller_connected() && (s_guard || (drive( 0, 0 ) >= 0 && start_guard())) && drive( small_motor, large_motor ) >= 0 )
        {
            s_small = small_motor;
            s_large = large_motor;
        }
        else
            s_retry_at = now + RUMBLE_RETRY_US;             // none, or its plugin has no rumble
    }
    sceKernelUnlockMutex( s_lock, 1 );
}

void vita_rumble_stop( void )
{
    if( s_lock < 0 || (!s_small && !s_large) )
        return;
    sceKernelLockMutex( s_lock, 1, NULL );
    stop_locked();
    sceKernelUnlockMutex( s_lock, 1 );
}
