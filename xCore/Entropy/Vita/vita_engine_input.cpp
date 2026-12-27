//==============================================================================
//  vita_engine_input.cpp -- the engine's input_* API (e_Input.hpp) on the Vita
//
//  The Vita reports itself as PS2 pad 0 (INPUT_PS2_* gadgets), so the game's
//  PS2 control code and button prompts work unchanged. Buttons, sticks and the
//  touch zones come from vita/src/vita_input.cpp (control scheme: vita_input.hpp).
//  Behaviour follows the PS2 driver (xCore/Entropy/PS2/ps2_pad.cpp):
//    - button bit = gadget - INPUT_PS2_BTN_L2, in the PS2 pad's own order
//    - stick Y is positive up (the PS2 negates the raw axis, so does this)
//    - pressure buttons read 0 or 1 (the Vita has no pressure-sensitive buttons)
//==============================================================================

#include "x_files.hpp"
#include "e_Input.hpp"
#include "vita_input.hpp"
#include "vita_rumble.hpp"

static vita_pad s_Pad;
static u32      s_Buttons;              // PS2 bit order, this frame
static u32      s_PrevButtons;          // PS2 bit order, previous frame
static u32      s_RealButtons;          // s_Buttons without the touch areas
static u32      s_TouchButtons;         // s_Buttons, the touch areas only
static xbool    s_Initialized = FALSE;

static void UpdateRumble( void );

//------------------------------------------------------------------------------
// Vita button bit to PS2 pad bit (gadget - INPUT_PS2_BTN_L2).
struct pad_map { u32 Vita; input_gadget PS2; };
static const pad_map s_Map[] =
{
    { VPAD_L2,       INPUT_PS2_BTN_L2       },
    { VPAD_R2,       INPUT_PS2_BTN_R2       },
    { VPAD_L1,       INPUT_PS2_BTN_L1       },
    { VPAD_R1,       INPUT_PS2_BTN_R1       },
    { VPAD_TRIANGLE, INPUT_PS2_BTN_TRIANGLE },
    { VPAD_CIRCLE,   INPUT_PS2_BTN_CIRCLE   },
    { VPAD_CROSS,    INPUT_PS2_BTN_CROSS    },
    { VPAD_SQUARE,   INPUT_PS2_BTN_SQUARE   },
    { VPAD_SELECT,   INPUT_PS2_BTN_SELECT   },
    { VPAD_L3,       INPUT_PS2_BTN_L_STICK  },
    { VPAD_R3,       INPUT_PS2_BTN_R_STICK  },
    { VPAD_START,    INPUT_PS2_BTN_START    },
    { VPAD_UP,       INPUT_PS2_BTN_L_UP     },
    { VPAD_RIGHT,    INPUT_PS2_BTN_L_RIGHT  },
    { VPAD_DOWN,     INPUT_PS2_BTN_L_DOWN   },
    { VPAD_LEFT,     INPUT_PS2_BTN_L_LEFT   },
};

static xbool IsPadButton( input_gadget G )
{
    return (G >= INPUT_PS2_BTN_L2) && (G <= INPUT_PS2_BTN_L_LEFT);
}

//------------------------------------------------------------------------------

void input_Init( void )
{
    vita_input_init();
    vita_rumble_init();
    x_memset( &s_Pad, 0, sizeof(s_Pad) );
    s_Buttons = s_PrevButtons = s_RealButtons = s_TouchButtons = 0;
    s_Initialized = TRUE;
}

void input_Kill( void )
{
    s_Initialized = FALSE;
    vita_rumble_stop();
}

xbool input_UpdateState( void )
{
    if( !s_Initialized )
        return FALSE;

    vita_input_poll( s_Pad );

    s_PrevButtons = s_Buttons;
    s_RealButtons = s_TouchButtons = 0;
    for( u32 i = 0; i < sizeof(s_Map) / sizeof(s_Map[0]); i++ )
    {
        const u32 Bit = 1u << (s_Map[i].PS2 - INPUT_PS2_BTN_L2);
        if( s_Pad.buttons & s_Map[i].Vita )  s_RealButtons  |= Bit;
        if( s_Pad.touch   & s_Map[i].Vita )  s_TouchButtons |= Bit;
    }
    s_Buttons = s_RealButtons | s_TouchButtons;
    UpdateRumble();
    return TRUE;
}

//------------------------------------------------------------------------------
// The controller layout (GamePad.cpp) moves the shoulder and stick buttons of an
// external controller, but not the touch areas: those keep the Vita's layout.

xbool vita_ControllerInUse( void )
{
    return s_Pad.controller;
}

xbool vita_IsLayoutPressed( input_gadget Bound, input_gadget Button, s32 ControllerID )
{
    if( ControllerID > 0 || !IsPadButton( Bound ) || !IsPadButton( Button ) )
        return FALSE;
    return ((s_RealButtons  >> (Button - INPUT_PS2_BTN_L2)) & 1) |
           ((s_TouchButtons >> (Bound  - INPUT_PS2_BTN_L2)) & 1);
}

//------------------------------------------------------------------------------
// One pad, controller 0. Other controllers and keyboard/mouse gadgets read as
// not pressed, as on the PS2 with nothing plugged in.

xbool input_IsPressed( input_gadget GadgetID, s32 ControllerID )
{
    if( ControllerID > 0 || !IsPadButton( GadgetID ) )
        return FALSE;
    return (s_Buttons >> (GadgetID - INPUT_PS2_BTN_L2)) & 1;
}

xbool input_WasPressed( input_gadget GadgetID, s32 ControllerID )
{
    if( ControllerID > 0 || !IsPadButton( GadgetID ) )
        return FALSE;
    return ((s_Buttons & ~s_PrevButtons) >> (GadgetID - INPUT_PS2_BTN_L2)) & 1;
}

f32 input_GetValue( input_gadget GadgetID, s32 ControllerID )
{
    if( ControllerID > 0 )
        return 0.0f;
    switch( GadgetID )
    {
        case INPUT_PS2_STICK_LEFT_X:    return  s_Pad.lx;
        case INPUT_PS2_STICK_LEFT_Y:    return -s_Pad.ly;     // up positive, as the PS2
        case INPUT_PS2_STICK_RIGHT_X:   return  s_Pad.rx;
        case INPUT_PS2_STICK_RIGHT_Y:   return -s_Pad.ry;
        default:
            // Pressure buttons: fully down or up.
            return input_IsPressed( GadgetID, ControllerID ) ? 1.0f : 0.0f;
    }
}

xbool input_IsPresent( input_gadget GadgetID, s32 ControllerID )
{
    switch( GadgetID )
    {
        case INPUT_PS2_QRY_PAD_PRESENT:     return ControllerID <= 0;   // the built-in pad, always there
        case INPUT_PS2_QRY_ANALOG_MODE:     return ControllerID <= 0;
        case INPUT_PS2_QRY_MEM_CARD_PRESENT:return TRUE;                // saves go to ux0:data (no cards)
        default:                            return FALSE;               // no mouse or keyboard
    }
}

//------------------------------------------------------------------------------
// Rumble, as the Xbox driver (xCore/Entropy/Xbox/Xbox_input.cpp, RumbleMgr) does it: an event doubles its
// intensity and adds it to what is left of the last one, the motors start at that strength and keep it until
// the duration or the intensity, which fades, runs out. The motors themselves: vita/src/vita_rumble.cpp.

enum rumble_type { RUMBLE_NONE, RUMBLE_START, RUMBLE_RUNNING };

// The Xbox takes 0.04 off per update, at 30 updates a second. By time here: the port runs at up to 60.
static const f32   RUMBLE_FADE_PER_SEC = 0.04f * 30.0f;

// The Xbox turns full intensity into 65536 for the heavy motor, which its 16-bit value holds as 0: from an event
// of 0.5 up only the light motor runs. Kept as players had it; FALSE runs both.
static const xbool RUMBLE_XBOX_HEAVY_WRAP = TRUE;

static rumble_type s_RumbleType;
static f32         s_RumbleIntensity;
static f32         s_RumbleDuration;        // seconds left
static s32         s_RumbleSmall, s_RumbleLarge;
static xbool       s_RumbleEnabled;         // the profile's vibration setting
static xbool       s_RumbleSuppressed;      // paused
static xbool       s_RumbleDisabled;        // a loading screen's thread runs
static xtimer      s_RumbleTimer;

static void ClearRumble( void )
{
    s_RumbleType      = RUMBLE_NONE;
    s_RumbleIntensity = 0.0f;
    s_RumbleDuration  = 0.0f;
    s_RumbleSmall     = s_RumbleLarge = 0;
    vita_rumble_stop();
}

static void UpdateRumble( void )
{
    f32 DeltaTime = 0.0f;
    if( s_RumbleTimer.IsRunning() )
    {
        DeltaTime = s_RumbleTimer.StopSec();
        s_RumbleTimer.Reset();
    }
    s_RumbleTimer.Start();

    // Only for the player who holds the controller: with the Vita's own controls in use it may lie on the table.
    if( s_RumbleDisabled || s_RumbleSuppressed || !s_RumbleEnabled || !s_Pad.controller )
    {
        ClearRumble();
        return;
    }

    if( s_RumbleType == RUMBLE_START )
    {
        const f32 I = s_RumbleIntensity;
        if( I >= 1.0f )
        {
            s_RumbleSmall = 255;
            s_RumbleLarge = RUMBLE_XBOX_HEAVY_WRAP ? 0 : 255;
        }
        else
            s_RumbleSmall = s_RumbleLarge = (I > 0.0f) ? (s32)(I * 256.0f) : 0;
        s_RumbleType = RUMBLE_RUNNING;
    }
    else if( s_RumbleType == RUMBLE_RUNNING )
    {
        s_RumbleIntensity -= RUMBLE_FADE_PER_SEC * DeltaTime;
        s_RumbleDuration  -= DeltaTime;
        if( !(s_RumbleIntensity > 0.0f) || !(s_RumbleDuration > 0.0f) )
        {
            ClearRumble();
            return;
        }
    }
    vita_rumble_set( s_RumbleSmall, s_RumbleLarge );
}

void input_Feedback( f32 Duration, f32 Intensity, s32 ControllerID )
{
    if( ControllerID > 0 )
        return;
    if( Intensity == 0.0f )
        s_RumbleIntensity  = 0.0f;
    else
        s_RumbleIntensity += Intensity * 2.0f;
    s_RumbleDuration = Duration;
    s_RumbleType     = RUMBLE_START;
}

void input_Feedback( s32 Count, feedback_envelope* pEnvelope, s32 ControllerID )    // the game has no caller
{
    if( ControllerID > 0 || Count <= 0 || !pEnvelope )
        return;
    s_RumbleIntensity = pEnvelope->Intensity;
    s_RumbleDuration  = pEnvelope->Duration;
    s_RumbleType      = RUMBLE_START;
}

void input_EnableFeedback( xbool State, s32 ControllerID )
{
    if( ControllerID > 0 )
        return;
    s_RumbleEnabled = State;
    if( !State )
        ClearRumble();
}

void input_SuppressFeedback( xbool Suppress )
{
    s_RumbleSuppressed = Suppress;
    if( Suppress )
        ClearRumble();
}

void input_ClearFeedback( void )
{
    ClearRumble();
}

// StateMgr.cpp, around the thread that draws the loading screens.
void xbox_DisableRumble( void )
{
    s_RumbleDisabled = TRUE;
    ClearRumble();
}

void xbox_EnableRumble( void )
{
    s_RumbleDisabled = FALSE;
}
