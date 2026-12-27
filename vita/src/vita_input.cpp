// vita_input.cpp -- see vita_input.hpp.
#include "vita_input.hpp"
#include "vita_log.hpp"
#include "vita_mixer.hpp"

#include <psp2/ctrl.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/touch.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

// Active area of each panel in its own units (front is 2x the screen, the
// rear panel is shorter). Read from the firmware rather than hard-coded.
struct panel { int min_x, min_y, max_x, max_y; };
static panel    s_front, s_back;
static uint32_t s_prev_held;

// Touch zones keep state between frames so a finger near a boundary does not
// flicker between two buttons (see vita_touch_zones).
struct touch_zone_state
{
    uint32_t held;              // VPAD_L2/R2/L3/R3 bits currently held via touch
    int      back_id[2];        // touch ids that started a rear press (-1 = none)
    int      back_bit[2];       // the button each of those ids owns
    int      front_id[SCE_TOUCH_MAX_REPORT];    // front: the same, one per finger; valid while front_bit is not 0
    uint32_t front_bit[SCE_TOUCH_MAX_REPORT];
    uint64_t front_time;        // the newest front sample used so far
};
static touch_zone_state s_zones = { 0, { -1, -1 }, { 0, 0 }, { 0 }, { 0 }, 0 };

static void read_panel( SceUInt32 port, panel& p )
{
    SceTouchPanelInfo info;
    memset( &info, 0, sizeof(info) );
    sceTouchGetPanelInfo( port, &info );
    p.min_x = info.minAaX; p.min_y = info.minAaY;
    p.max_x = info.maxAaX; p.max_y = info.maxAaY;
}

void vita_input_init( void )
{
    sceCtrlSetSamplingMode( SCE_CTRL_MODE_ANALOG_WIDE );
    sceCtrlSetSamplingModeExt( SCE_CTRL_MODE_ANALOG_WIDE );     // external controllers
    int rf = sceTouchSetSamplingState( SCE_TOUCH_PORT_FRONT, SCE_TOUCH_SAMPLING_STATE_START );
    int rb = sceTouchSetSamplingState( SCE_TOUCH_PORT_BACK,  SCE_TOUCH_SAMPLING_STATE_START );
    // SDL's Vita backend and the VitaSDK touch sample both enable force
    // reporting on both panels; rear touch works for them and not (yet) for us.
    int ff = sceTouchEnableTouchForce( SCE_TOUCH_PORT_FRONT );
    int fb = sceTouchEnableTouchForce( SCE_TOUCH_PORT_BACK );
    read_panel( SCE_TOUCH_PORT_FRONT, s_front );
    read_panel( SCE_TOUCH_PORT_BACK,  s_back );
    vita_log( VB_INFO, "input: front panel %d..%d x %d..%d (sampling 0x%08X, force 0x%08X), "
              "rear panel %d..%d x %d..%d (sampling 0x%08X, force 0x%08X)",
              s_front.min_x, s_front.max_x, s_front.min_y, s_front.max_y, rf, ff,
              s_back.min_x, s_back.max_x, s_back.min_y, s_back.max_y, rb, fb );
}

// Dead zones: 8% on the Vita's own sticks, 5% on a controller. A controller's left (moves) and right (aims) have
// their own, set in Port Settings (dlg_PortSettings.cpp).
static const float DEAD_VITA = 0.08f;
static float       s_dead_controller[2] = { 0.05f, 0.05f };

void vita_input_controller_deadzone( int stick, int percent )
{
    s_dead_controller[stick ? 1 : 0] = percent < 0 ? 0.0f : percent > 90 ? 0.9f : percent / 100.0f;
}

// Map one stick axis (0..255, centre 128) to -1..1 with a radial-ish dead zone.
static float axis( uint8_t v, float dead )
{
    float f = ((int)v - 128) / 127.0f;
    if( f >  1.0f ) f =  1.0f;
    if( f < -1.0f ) f = -1.0f;
    if( fabsf( f ) < dead ) return 0.0f;
    return (f > 0 ? f - dead : f + dead) / (1.0f - dead);
}

// Decide which of VPAD_L2, VPAD_R2 (rear panel) and VPAD_L3, VPAD_R3 (front
// panel corners) are held this frame, from this frame's touch reports.
//
// front/back: this frame's reports (report[i].x/.y in panel units, .id stable
// for as long as a finger stays down). fp/bp: each panel's active area.
// state: persists across frames; state.held is the result.
// ---- Touch tunables: first guesses, to be adjusted from play-testing. ----
// Rear panel: ignore touches that *start* in the top or bottom band, where the
// fingers rest while holding the Vita.
static const bool  REAR_IGNORE_EDGES  = true;
static const float REAR_EDGE_FRAC     = 0.15f;  // each band = 15% of rear panel height
// Front panel: corner size as a fraction of the panel, about 33 x 22 mm. The middle third of the
// height stays free: Square, the D-pad and the sticks are next to it, and thumbs brush the edge there.
static const float CORNER_W_FRAC      = 0.30f;
static const float CORNER_H_FRAC      = 0.35f;

static bool report_present( const SceTouchData& d, int id )
{
    for( unsigned i = 0; i < d.reportNum; i++ )
        if( d.report[i].id == id )
            return true;
    return false;
}

// Front corners: top-left/top-right = L2/R2 (stand-in while the rear pad returns blank reports),
// bottom-left/bottom-right = L3/R3. A finger keeps the button of the first corner it is in until it
// lifts, so a thumb that rolls over the edge does not press twice.
// samples: the panel's last n readings, in any order. All that are new since the last call count, so a
// tap that began and ended during one slow frame is still held for this frame.
static uint32_t vita_front_corners( const SceTouchData* samples, int n, const panel& fp, touch_zone_state& state )
{
    const int cw = (int)((fp.max_x - fp.min_x) * CORNER_W_FRAC);
    const int ch = (int)((fp.max_y - fp.min_y) * CORNER_H_FRAC);
    uint32_t held = 0, now = 0;
    for( int i = 0; i < SCE_TOUCH_MAX_REPORT; i++ )
        now |= state.front_bit[i];                      // no new reading: as before
    uint64_t newest = 0;
    for( int i = 0; i < n; i++ )
        if( samples[i].timeStamp > newest )
            newest = samples[i].timeStamp;
    if( newest && newest < state.front_time )
        state.front_time = newest - 1;                  // the clock went back: go on from here
    for( ;; )
    {
        const SceTouchData* d = NULL;                   // the oldest one not used yet
        for( int i = 0; i < n; i++ )
            if( samples[i].timeStamp > state.front_time && (!d || samples[i].timeStamp < d->timeStamp) )
                d = &samples[i];
        if( !d )
            break;
        state.front_time = d->timeStamp;

        for( int i = 0; i < SCE_TOUCH_MAX_REPORT; i++ )
            if( state.front_bit[i] && !report_present( *d, state.front_id[i] ) )
                state.front_bit[i] = 0;                 // lifted
        for( unsigned k = 0; k < d->reportNum && k < SCE_TOUCH_MAX_REPORT; k++ )
        {
            const SceTouchReport& r = d->report[k];
            int  slot = -1;
            bool owner = false;
            for( int i = 0; i < SCE_TOUCH_MAX_REPORT; i++ )
            {
                if( !state.front_bit[i] )               slot  = i;
                else if( state.front_id[i] == r.id )    owner = true;
            }
            const bool top  = r.y < fp.min_y + ch, bottom = r.y > fp.max_y - ch;
            const bool left = r.x < fp.min_x + cw, right  = r.x > fp.max_x - cw;
            if( owner || slot < 0 || !(top || bottom) || !(left || right) )
                continue;
            state.front_id[slot]  = r.id;
            state.front_bit[slot] = left ? (top ? VPAD_L2 : VPAD_L3) : (top ? VPAD_R2 : VPAD_R3);
        }
        now = 0;
        for( int i = 0; i < SCE_TOUCH_MAX_REPORT; i++ )
            now |= state.front_bit[i];
        held |= now;
    }
    return held | now;
}

static void vita_touch_zones( const SceTouchData* front, int front_num, const SceTouchData& back,
                              const panel& fp, const panel& bp, touch_zone_state& state )
{
    uint32_t held = 0;

    // Rear -> L2 / R2. A finger owns the button it started on until it lifts,
    // so resting on the centre line never flickers, and sliding into an edge
    // band after a valid start keeps the press.
    for( int s = 0; s < 2; s++ )
        if( state.back_id[s] >= 0 && !report_present( back, state.back_id[s] ) )
            state.back_id[s] = -1;

    const int rear_h   = bp.max_y - bp.min_y;
    const int edge     = REAR_IGNORE_EDGES ? (int)(rear_h * REAR_EDGE_FRAC) : 0;
    const int mid_x    = (bp.min_x + bp.max_x) / 2;
    for( unsigned i = 0; i < back.reportNum; i++ )
    {
        const SceTouchReport& r = back.report[i];
        if( state.back_id[0] == r.id || state.back_id[1] == r.id )
            continue;                                   // already owns a button
        if( r.y < bp.min_y + edge || r.y > bp.max_y - edge )
            continue;                                   // resting grip, not a press
        int slot = (state.back_id[0] < 0) ? 0 : (state.back_id[1] < 0) ? 1 : -1;
        if( slot < 0 )
            continue;                                   // two fingers already pressing
        state.back_id[slot]  = r.id;
        state.back_bit[slot] = (r.x < mid_x) ? VPAD_L2 : VPAD_R2;
    }
    for( int s = 0; s < 2; s++ )
        if( state.back_id[s] >= 0 )
            held |= state.back_bit[s];

    held |= vita_front_corners( front, front_num, fp, state );
    state.held = held;
}

static float stronger( float a, float b )
{
    return (fabsf( b ) > fabsf( a )) ? b : a;
}

// Which of the two the player is using: the layout, the prompts and the dead
// zone follow it. It changes with a new press or stick push, never with one that
// is held, so a resting finger or a drifting stick does not switch it.
static bool s_use_controller;

static void use_controller( bool on )
{
    if( on == s_use_controller )
        return;
    s_use_controller = on;
    static int s_lines;
    if( s_lines < 40 )
    {
        s_lines++;
        vita_log( VB_INFO, "input: now using the %s", on ? "controller" : "Vita's own controls" );
    }
}

static bool sticks_pushed( const SceCtrlData& c )
{
    return axis( c.lx, 0.4f ) != 0.0f || axis( c.ly, 0.4f ) != 0.0f || axis( c.rx, 0.4f ) != 0.0f || axis( c.ry, 0.4f ) != 0.0f;
}

// The Vita's own buttons and an external controller (DualShock 3 or 4) as one
// pad. Only the "2" calls have L2, R2, L3 and R3: they report the console's
// shoulder buttons as L1/R1 and use the LTRIGGER/RTRIGGER bits for L2/R2.
//   port 0: the console, and controllers added by plugins such as ds4vita
//   port 1: the first controller on a PS TV, or on a Vita with MiniVitaTV
// touch: the touch areas held this frame, which only the Vita has.
// Fills in pad.controller and the sticks, returns the SCE_CTRL_ buttons.
static uint32_t read_pads( vita_pad& pad, uint32_t& touch )
{
    SceCtrlData ctrl;
    memset( &ctrl, 0, sizeof(ctrl) );
    ctrl.lx = ctrl.ly = ctrl.rx = ctrl.ry = 128;
    SceCtrlData d;
    if( sceCtrlPeekBufferPositive2( 0, &d, 1 ) > 0 )
        ctrl = d;

    // A controller can connect at any time: look once a second.
    static int      s_type = -1, s_wait;
    static uint32_t s_seen;             // L2/R2/L3/R3 seen: only a controller has them
    if( --s_wait < 0 )
    {
        s_wait = 60;
        SceCtrlPortInfo info;
        memset( &info, 0, sizeof(info) );
        const int type = (sceCtrlGetControllerPortInfo( &info ) >= 0) ? info.port[1] : 0;
        if( type != s_type )
            vita_log( VB_INFO, "input: controller port 1: type %d (0 none, 4 DualShock 3, 8 DualShock 4)", type );
        if( type == SCE_CTRL_TYPE_UNPAIRED && s_type > 0 )
        {
            s_seen = 0;                 // it was disconnected
            use_controller( false );
        }
        else if( type > 0 && s_type <= 0 )
            use_controller( true );     // it was connected
        s_type = type;
    }
    // A PS TV has the controller on port 1. On a Vita, ds4vita and ds3vita report its type there,
    // but press its buttons on port 0. There, port 1 is in use only once it has a button that
    // port 0 has not: it may just repeat port 0.
    static const bool s_tv = sceKernelIsPSVitaTV() > 0;
    static bool s_port1;
    if( s_type == SCE_CTRL_TYPE_UNPAIRED )
        s_port1 = false;
    bool own_port = false;              // the controller is in d, apart from the console

    static uint32_t s_prev_touch, s_prev_vita, s_prev_pad;
    static bool     s_prev_vita_stick, s_prev_pad_stick;
    const uint32_t  ANY = SCE_CTRL_CROSS | SCE_CTRL_CIRCLE | SCE_CTRL_SQUARE | SCE_CTRL_TRIANGLE | SCE_CTRL_UP | SCE_CTRL_DOWN |
                          SCE_CTRL_LEFT | SCE_CTRL_RIGHT | SCE_CTRL_START | SCE_CTRL_SELECT | SCE_CTRL_L1 | SCE_CTRL_R1;
    const uint32_t  EXTRA = SCE_CTRL_L2 | SCE_CTRL_R2 | SCE_CTRL_L3 | SCE_CTRL_R3;
    // ds4vita turns the DualShock 4's touchpad into touches on the Vita's screen, so a brush of it threw a
    // grenade. While that controller is in use, take out every touch that starts, until it ends. The Vita's
    // own L or R brings the touch areas back (below).
    static uint32_t s_ignored;
    const uint32_t  new_touch = touch & ~s_prev_touch;
    const bool      travel    = ctrl.lt > 30 || ctrl.rt > 30;   // only the DualShock 4's triggers have it
    s_prev_touch = touch;
    s_ignored   &= touch;
    if( travel || (s_use_controller && s_type == SCE_CTRL_TYPE_DS4 && !s_port1) )
        s_ignored |= new_touch;
    touch &= ~s_ignored;
    bool vita_used = (new_touch & touch) != 0;
    bool pad_used  = false;
    if( s_type != SCE_CTRL_TYPE_UNPAIRED && sceCtrlPeekBufferPositive2( 1, &d, 1 ) > 0 && (s_tv || s_port1 || (d.buttons & ~ctrl.buttons)) )
    {
        if( !s_port1 )
            vita_log( VB_INFO, "input: the controller has its own port" );
        s_port1 = true;
        // Port 0 can repeat this controller in the console's layout, without
        // an L2/R2: do not let those count as L1/R1 as well.
        if( (d.buttons & SCE_CTRL_L2) && !(d.buttons & SCE_CTRL_L1) ) ctrl.buttons &= ~SCE_CTRL_L1;
        if( (d.buttons & SCE_CTRL_R2) && !(d.buttons & SCE_CTRL_R1) ) ctrl.buttons &= ~SCE_CTRL_R1;
        // What port 0 repeats does not count as the Vita's
        const uint32_t vita_buttons = ctrl.buttons & ANY;
        const uint32_t pad_buttons  = d.buttons & (ANY | EXTRA);
        const bool     vita_stick   = sticks_pushed( ctrl );
        const bool     pad_stick    = sticks_pushed( d );
        vita_used |= (vita_buttons & ~s_prev_vita & ~pad_buttons) || (vita_stick && !s_prev_vita_stick && !pad_stick);
        pad_used   = (pad_buttons & ~s_prev_pad) || (pad_stick && !s_prev_pad_stick);
        s_prev_vita = vita_buttons;  s_prev_vita_stick = vita_stick;
        s_prev_pad  = pad_buttons;   s_prev_pad_stick  = pad_stick;
        ctrl.buttons |= d.buttons;
        own_port = true;
    }
    else
    {
        // Mixed on port 0. Only a controller has these four buttons and only the Vita has the
        // touch areas; the rest could be either and changes nothing.
        const uint32_t pad_buttons = ctrl.buttons & EXTRA;
        pad_used   = (pad_buttons & ~s_prev_pad) != 0;
        s_prev_pad = pad_buttons;
        if( s_type == SCE_CTRL_TYPE_DS4 )
        {
            // Its L2 and R2 arrive as the Vita's L and R do, but with travel
            static bool s_prev_travel;
            static int  s_no_travel;                // frames L or R has been down without any
            pad_used     |= travel && !s_prev_travel;
            s_prev_travel = travel;
            if( !(ctrl.buttons & (SCE_CTRL_L1 | SCE_CTRL_R1)) )
                s_no_travel = 0;
            else if( ctrl.lt || ctrl.rt )
                s_no_travel = -1;                   // not the Vita's, until it is let go
            else if( s_no_travel >= 0 && s_no_travel < 3 && ++s_no_travel == 3 )
                vita_used = true;
        }
    }
    if( pad_used || s_tv )  use_controller( true );
    else if( vita_used )    use_controller( false );

    if( !own_port && s_type > 0 && s_use_controller )
    {
        // These plugins press the L2 the console's own L is, and Positive2 swaps the console's
        // L and R with L1 and R1: a controller's L1 arrives as L2 and its L2 as L1. Swap them
        // back. The console's L and R are L2 and R2 then: they still aim and fire. With the
        // Vita in use they stay L1 and R1, which aim and fire in its layout.
        const uint32_t b = ctrl.buttons;
        ctrl.buttons = b & ~(SCE_CTRL_L1 | SCE_CTRL_R1 | SCE_CTRL_L2 | SCE_CTRL_R2);
        if( b & SCE_CTRL_L1 ) ctrl.buttons |= SCE_CTRL_L2;
        if( b & SCE_CTRL_L2 ) ctrl.buttons |= SCE_CTRL_L1;
        if( b & SCE_CTRL_R1 ) ctrl.buttons |= SCE_CTRL_R2;
        if( b & SCE_CTRL_R2 ) ctrl.buttons |= SCE_CTRL_R1;
    }

    // Once per button, so a log shows whether a controller's extra buttons arrive.
    const uint32_t extra = ctrl.buttons & (SCE_CTRL_L2 | SCE_CTRL_R2 | SCE_CTRL_L3 | SCE_CTRL_R3);
    if( extra & ~s_seen )
    {
        s_seen |= extra;
        vita_log( VB_INFO, "input: controller buttons seen so far (%s):%s%s%s%s", own_port ? "own port" : "plugin", (s_seen & SCE_CTRL_L2) ? " L2" : "",
                  (s_seen & SCE_CTRL_R2) ? " R2" : "", (s_seen & SCE_CTRL_L3) ? " L3" : "", (s_seen & SCE_CTRL_R3) ? " R3" : "" );
    }
    // Not every plugin (or emulator) reports a type: use_controller() goes by the buttons too
    pad.controller = s_use_controller;

    // On port 0 the controller's sticks are mixed with the Vita's: the controller's dead zones for both
    const bool  mixed = pad.controller && !own_port;
    const float dead_l = mixed ? s_dead_controller[0] : DEAD_VITA;
    const float dead_r = mixed ? s_dead_controller[1] : DEAD_VITA;
    pad.lx = axis( ctrl.lx, dead_l ); pad.ly = axis( ctrl.ly, dead_l );
    pad.rx = axis( ctrl.rx, dead_r ); pad.ry = axis( ctrl.ry, dead_r );
    if( own_port )
    {
        pad.lx = stronger( pad.lx, axis( d.lx, s_dead_controller[0] ) );
        pad.ly = stronger( pad.ly, axis( d.ly, s_dead_controller[0] ) );
        pad.rx = stronger( pad.rx, axis( d.rx, s_dead_controller[1] ) );
        pad.ry = stronger( pad.ry, axis( d.ry, s_dead_controller[1] ) );
    }
    return ctrl.buttons;
}

void vita_input_poll( vita_pad& pad )
{
    static const int FRONT_SAMPLES = 8;                 // 8 readings at 60 a second: frames of up to 133 ms
    SceTouchData fronts[FRONT_SAMPLES], back;
    memset( fronts, 0, sizeof(fronts) );
    memset( &back,  0, sizeof(back) );
    int pf = sceTouchPeek( SCE_TOUCH_PORT_FRONT, fronts, FRONT_SAMPLES );
    int pb = sceTouchPeek( SCE_TOUCH_PORT_BACK,  &back,  1 );
    if( pf < 0 ) pf = 0;                                // a PS TV
    if( pb < 0 ) back.reportNum  = 0;
    vita_touch_zones( fronts, pf, back, s_front, s_back, s_zones );
    int newest = 0;
    for( int i = 1; i < pf; i++ )
        if( fronts[i].timeStamp > fronts[newest].timeStamp )
            newest = i;
    const SceTouchData& front = fronts[newest];

    uint32_t       touch   = s_zones.held;
    const uint32_t buttons = read_pads( pad, touch );

    // Only the Vita's own speakers need the louder mix
    static const bool s_tv = sceKernelIsPSVitaTV() > 0;
    static int s_headphones = -1;
    const int headphones = (buttons & SCE_CTRL_HEADPHONE) ? 1 : 0;
    if( headphones != s_headphones )
    {
        s_headphones = headphones;
        vita_mixer_speakers( !headphones && !s_tv );
        vita_log( VB_INFO, "input: sound comes out of the %s", s_tv ? "TV" : headphones ? "headphones" : "speakers" );
    }

#if !defined(X_RETAIL)
    // Rear-touch diagnostics: log every change in what the rear panel reports
    // and what the zones made of it, so a lost press can be traced to
    // "no reports", "rejected as grip" or "zone logic".
    {
        static int      s_last_pb = 1, s_last_num = -1, s_lines;
        static uint32_t s_last_bits;
        uint32_t bits = s_zones.held & (VPAD_L2 | VPAD_R2);
        if( s_lines < 300 && (pb != s_last_pb || (int)back.reportNum != s_last_num || bits != s_last_bits) )
        {
            s_lines++;
            const int edge = REAR_IGNORE_EDGES ? (int)((s_back.max_y - s_back.min_y) * REAR_EDGE_FRAC) : 0;
            if( back.reportNum == 0 )
                vita_log( VB_INFO, "rear: peek 0x%08X, 0 reports, L2 %d R2 %d", pb,
                          !!(bits & VPAD_L2), !!(bits & VPAD_R2) );
            else
                vita_log( VB_INFO, "rear: peek 0x%08X, %d report(s), first id %d at %d,%d (valid y %d..%d), "
                          "L2 %d R2 %d, slots %d/%d", pb, back.reportNum, back.report[0].id,
                          back.report[0].x, back.report[0].y, s_back.min_y + edge, s_back.max_y - edge,
                          !!(bits & VPAD_L2), !!(bits & VPAD_R2), s_zones.back_id[0], s_zones.back_id[1] );
            s_last_pb = pb; s_last_num = (int)back.reportNum; s_last_bits = bits;
        }

        // Once a second, every report on both panels with its timestamp: shows
        // whether rear reports are real fingers (positions move, timestamp
        // advances) or stuck ones that fill all 4 rear slots.
        static SceUInt64 s_next_dump;
        static int       s_dumps;
        if( s_dumps < 60 && back.timeStamp >= s_next_dump && (back.reportNum > 0 || front.reportNum > 0) )
        {
            s_dumps++;
            s_next_dump = back.timeStamp + 1000000;
            // All 8 slots, not just reportNum, with the info flags: shows
            // whether real touches land past the 4 blank ones.
            char line[320];
            int  n = 0;
            for( unsigned i = 0; i < SCE_TOUCH_MAX_REPORT; i++ )
                n += snprintf( line + n, sizeof(line) - n, " [id %d %d,%d f%d i%X]", back.report[i].id,
                               back.report[i].x, back.report[i].y, back.report[i].force, back.report[i].info );
            vita_log( VB_INFO, "rear dump: t %llu us, status %u, %u report(s):%s | front %u report(s)%s",
                      (unsigned long long)back.timeStamp, (unsigned)back.status, (unsigned)back.reportNum,
                      n ? line : "", (unsigned)front.reportNum,
                      front.reportNum ? "" : "" );
            if( front.reportNum )
                vita_log( VB_INFO, "front dump: first id %d at %d,%d", front.report[0].id,
                          front.report[0].x, front.report[0].y );
        }
    }
#endif
    pad.raw_front = front.reportNum;
    pad.raw_back  = back.reportNum;

    static const struct { uint32_t sce, vpad; } map[] = {
        { SCE_CTRL_CROSS,  VPAD_CROSS }, { SCE_CTRL_CIRCLE,   VPAD_CIRCLE },
        { SCE_CTRL_SQUARE, VPAD_SQUARE }, { SCE_CTRL_TRIANGLE, VPAD_TRIANGLE },
        { SCE_CTRL_L1,    VPAD_L1 },     { SCE_CTRL_R1,       VPAD_R1 },
        { SCE_CTRL_L2,    VPAD_L2 },     { SCE_CTRL_R2,       VPAD_R2 },    // these four: a controller only
        { SCE_CTRL_L3,    VPAD_L3 },     { SCE_CTRL_R3,       VPAD_R3 },
        { SCE_CTRL_UP,    VPAD_UP },     { SCE_CTRL_DOWN,     VPAD_DOWN },
        { SCE_CTRL_LEFT,  VPAD_LEFT },   { SCE_CTRL_RIGHT,    VPAD_RIGHT },
        { SCE_CTRL_START, VPAD_START },  { SCE_CTRL_SELECT,   VPAD_SELECT },
    };
    uint32_t held = 0;
    for( unsigned i = 0; i < sizeof(map) / sizeof(map[0]); i++ )
        if( buttons & map[i].sce )
            held |= map[i].vpad;
    pad.buttons = held;
    pad.touch   = touch & (VPAD_L2 | VPAD_R2 | VPAD_L3 | VPAD_R3);
    held |= pad.touch;

    pad.pressed  = held & ~s_prev_held;
    pad.released = s_prev_held & ~held;
    pad.held     = held;
    s_prev_held  = held;
}
