//==============================================================================
//  dlg_vita_online.cpp -- the two Multiplayer screens the Vita has its own of
//
//  "connect info"  waits for the Wi-Fi connection and opens the game's socket
//  "online menu"   Join Game, Host Game, Edit Profile, Disconnect
//
//  The originals (dlg_OnlineConnect.cpp, dlg_OnlineMain.cpp and their Xbox
//  versions) sign in to Xbox Live or GameSpy, which no longer exist, and offer
//  friends, stats and downloads, which need them. These use the same classes,
//  names and results, so state_mgr runs them unchanged, and every screen after
//  them is the game's own.
//
//  Split Screen is not implemented: its dialog is not registered, and the main
//  menu hides it (dlg_MainMenu.hpp), because opening it would crash.
//==============================================================================

#include "Entropy.hpp"

#include "UI/ui_button.hpp"
#include "UI/ui_font.hpp"
#include "UI/ui_manager.hpp"
#include "UI/ui_text.hpp"

#include "dlg_OnlineConnect.hpp"
#include "dlg_OnlineMain.hpp"
#include "AudioMgr/AudioMgr.hpp"
#include "Configuration/GameConfig.hpp"
#include "NetworkMgr/MatchMgr.hpp"
#include "NetworkMgr/NetworkMgr.hpp"
#include "StateMgr/StateMgr.hpp"
#include "StringMgr/StringMgr.hpp"
#include "vita_log.hpp"

#define CONNECT_SECONDS     20.0f       // the Wi-Fi needs several seconds after the Vita wakes up

void dlg_multi_player_register( ui_manager* pManager ) { (void)pManager; }

//==============================================================================
//  The look of the menus: green glass with bars that move down

static void RenderPanel( const irect& Position )
{
    static s32 s_Offset = 0;
    const s32    Gap   = 9;
    const s32    Width = 4;
    const xcolor Glass( 56,115,58,64 );
    const xcolor Bar  ( 56,115,58,30 );

    irect r( Position.l + 22, Position.t, Position.r - 23, Position.b );
    g_UiMgr->RenderGouraudRect( r, Glass, Glass, Glass, Glass, FALSE );
    for( s32 y = r.t + s_Offset; y < r.b; y += Gap )
        g_UiMgr->RenderGouraudRect( irect( r.l, y, r.r, MIN( y + Width, r.b ) ), Bar, Bar, Bar, Bar, FALSE );

    if( ++s_Offset > Gap )
        s_Offset = 0;
}

static dlg_popup* OpenPopup( s32 UserID )
{
    return (dlg_popup*)g_UiMgr->OpenDialog( UserID, "popup", g_UiMgr->GetUserBounds( g_UiUserID ), NULL,
        ui_win::WF_VISIBLE|ui_win::WF_BORDER|ui_win::WF_DLG_CENTER|ui_win::WF_USE_ABSOLUTE|ui_win::WF_INPUTMODAL );
}

//==============================================================================
//  "connect info"
//==============================================================================

enum { IDC_CONNECT_NAV_TEXT };

static ui_manager::control_tem s_ConnectControls[] =
{
    { IDC_CONNECT_NAV_TEXT, "IDS_NULL", "text", 0, 0, 0, 0, 0, 0, 0, 0, ui_win::WF_VISIBLE | ui_win::WF_SCALE_XPOS | ui_win::WF_SCALE_XSIZE },
};

static ui_manager::dialog_tem s_ConnectDialog =
{
    "IDS_ONLINE_CONNECT", 1, 9, sizeof(s_ConnectControls)/sizeof(ui_manager::control_tem), &s_ConnectControls[0], 0
};

void dlg_online_connect_register( ui_manager* pManager )
{
    pManager->RegisterDialogClass( "connect info", &s_ConnectDialog, &dlg_online_connect_factory );
}

ui_win* dlg_online_connect_factory( s32 UserID, ui_manager* pManager, ui_manager::dialog_tem* pDialogTem, const irect& Position, ui_win* pParent, s32 Flags, void* pUserData )
{
    dlg_online_connect* pDialog = new dlg_online_connect;
    pDialog->Create( UserID, pManager, pDialogTem, Position, pParent, Flags, pUserData );
    return (ui_win*)pDialog;
}

dlg_online_connect::dlg_online_connect ( void ) { }
dlg_online_connect::~dlg_online_connect( void ) { Destroy(); }

xbool dlg_online_connect::Create( s32 UserID, ui_manager* pManager, ui_manager::dialog_tem* pDialogTem, const irect& Position, ui_win* pParent, s32 Flags, void* pUserData )
{
    (void)pUserData;
    const xbool Success = ui_dialog::Create( UserID, pManager, pDialogTem, Position, pParent, Flags );

    m_pNavText = (ui_text*)FindChildByID( IDC_CONNECT_NAV_TEXT );
    m_pNavText->SetFlag( ui_win::WF_VISIBLE, FALSE );      // the message box shows its own

    m_PopUp        = NULL;
    m_PopUpResult  = DLG_POPUP_IDLE;
    m_ConnectState = CONNECT_IDLE;
    m_Timeout      = 0.0f;

    g_UiMgr->DisableScreenHighlight();
    InitScreenScaling( Position );
    m_State = DIALOG_STATE_ACTIVE;
    return Success;
}

void dlg_online_connect::Destroy( void )
{
    ui_dialog::Destroy();
    g_UiMgr->ResetScreenWipe();
}

//==============================================================================
//  state_mgr opens this screen twice: to connect, and after the player chose a
//  profile to sign in. There is no account to sign in to, so the second time it
//  leaves at once.

void dlg_online_connect::Configure( connect_mode ConnectMode )
{
    m_ConnectState = (ConnectMode == CONNECT_MODE_AUTH_USER) ? CONNECT_DONE : CONNECT_INIT;
}

void dlg_online_connect::Render( s32 ox, s32 oy )
{
    RenderPanel( m_CurrPos );
    ui_dialog::Render( ox, oy );
    g_UiMgr->RenderGlowBar();
}

void dlg_online_connect::OnPadSelect( ui_win* pWin ) { (void)pWin; }   // the message box takes all buttons
void dlg_online_connect::OnPadBack  ( ui_win* pWin ) { (void)pWin; }

//==============================================================================

void dlg_online_connect::OnUpdate( ui_win* pWin, f32 DeltaTime )
{
    (void)pWin;

    if( g_UiMgr->IsScreenScaling() && UpdateScreenScaling( DeltaTime ) )
        return;
    g_UiMgr->UpdateGlowBar( DeltaTime );

    if( m_State != DIALOG_STATE_ACTIVE )
        return;

    // The message box closes itself when a button is pressed: Cancel while
    // connecting, OK after a failure. Both lead back to the main menu.
    if( m_PopUp && (m_PopUpResult != DLG_POPUP_IDLE) )
    {
        m_PopUp = NULL;
        g_ActiveConfig.SetExitReason( GAME_EXIT_CONTINUE );
        m_State = DIALOG_STATE_BACK;
        return;
    }

    net_socket& Socket = g_NetworkMgr.GetSocket();
    irect       r( 0, 0, 300, 160 );

    switch( m_ConnectState )
    {
    case CONNECT_INIT:
        g_ActiveConfig.SetExitReason( GAME_EXIT_CONTINUE );
        g_NetworkMgr.SetOnline( TRUE );
        m_Timeout = CONNECT_SECONDS;
        m_PopUp   = OpenPopup( m_UserID );
        m_PopUp->Configure( r, g_StringTableMgr( "ui", "IDS_NETWORK_POPUP" ), FALSE, TRUE, FALSE,
                            g_StringTableMgr( "ui", "IDS_ONLINE_CONNECT_CONNECTING" ),
                            g_StringTableMgr( "ui", "IDS_NAV_CANCEL" ), &m_PopUpResult );
        m_ConnectState = CONNECT_WAIT;
        break;

    case CONNECT_WAIT:
        net_GetInterfaceInfo( -1, m_Info );
        if( m_Info.Address && (!Socket.IsEmpty() || Socket.Bind( NET_GAME_PORT, NET_FLAGS_BROADCAST )) )
        {
            m_Broadcast.Setup( m_Info.Broadcast, NET_GAME_PORT );
            g_MatchMgr.Init( Socket, m_Broadcast );
            g_UiMgr->EndDialog( m_UserID, TRUE );
            m_PopUp        = NULL;
            m_ConnectState = CONNECT_DONE;
            break;
        }

        m_Timeout -= DeltaTime;
        if( m_Timeout < 0.0f )
        {
            // The game's own texts speak of a network cable or adapter
            const xbool Broken = m_Info.Address || !net_IsInited();     // not the player's Wi-Fi settings
            vita_log( VB_INFO, "multiplayer: %s", !net_IsInited() ? "the network did not start" :
                                                  m_Info.Address  ? "the socket did not open" : "no Wi-Fi connection" );
            g_UiMgr->EndDialog( m_UserID, TRUE );
            m_PopUp = OpenPopup( m_UserID );
            m_PopUp->Configure( r, g_StringTableMgr( "ui", "IDS_NETWORK_POPUP" ), TRUE, FALSE, FALSE,
                                xwstring( Broken ? "The network could not be used. Please restart the game."
                                                         : "Not connected to Wi-Fi. Please check the Wi-Fi settings of your PS Vita." ),
                                g_StringTableMgr( "ui", "IDS_NAV_OK" ), &m_PopUpResult );
            m_ConnectState = CONNECT_FAILED_WAIT;
        }
        break;

    case CONNECT_DONE:
        m_State = DIALOG_STATE_EXIT;
        break;

    default:
        break;
    }
}

//==============================================================================
//  "online menu"
//==============================================================================

#define ONLINE_BUTTON( ID, String, Row ) \
    { ID, String, "button", 90, 60 + 40*(Row), 120, 40, 0, Row, 1, 1, ui_win::WF_VISIBLE | ui_win::WF_SCALE_XPOS | ui_win::WF_SCALE_XSIZE }

static ui_manager::control_tem s_MainControls[] =
{
    ONLINE_BUTTON( IDC_ONLINE_JOIN,         "IDS_ONLINE_JOIN",         0 ),
    ONLINE_BUTTON( IDC_ONLINE_HOST,         "IDS_ONLINE_HOST",         1 ),
    ONLINE_BUTTON( IDC_ONLINE_EDIT_PROFILE, "IDS_ONLINE_EDIT_PROFILE", 2 ),
    ONLINE_BUTTON( IDC_ONLINE_SIGN_OUT,     "IDS_SIGN_OUT_PS2",        3 ),    // "Disconnect"
    { IDC_ONLINE_NAV_TEXT, "IDS_NULL", "text", 0, 0, 0, 0, 0, 0, 0, 0, ui_win::WF_VISIBLE | ui_win::WF_SCALE_XPOS | ui_win::WF_SCALE_XSIZE },
};

static ui_manager::dialog_tem s_MainDialog =
{
    "IDS_ONLINE_MAIN", 1, 9, sizeof(s_MainControls)/sizeof(ui_manager::control_tem), &s_MainControls[0], 0
};

#define ONLINE_BUTTONS 4

version_check dlg_online_main::m_VersionCheckState = VERSION_CHECK_NO_CONTENT_AVAILABLE;

void dlg_online_main_register( ui_manager* pManager )
{
    pManager->RegisterDialogClass( "online menu", &s_MainDialog, &dlg_online_main_factory );
}

ui_win* dlg_online_main_factory( s32 UserID, ui_manager* pManager, ui_manager::dialog_tem* pDialogTem, const irect& Position, ui_win* pParent, s32 Flags, void* pUserData )
{
    dlg_online_main* pDialog = new dlg_online_main;
    pDialog->Create( UserID, pManager, pDialogTem, Position, pParent, Flags, pUserData );
    return (ui_win*)pDialog;
}

dlg_online_main::dlg_online_main ( void ) { }
dlg_online_main::~dlg_online_main( void ) { Destroy(); }

xbool dlg_online_main::Create( s32 UserID, ui_manager* pManager, ui_manager::dialog_tem* pDialogTem, const irect& Position, ui_win* pParent, s32 Flags, void* pUserData )
{
    (void)pUserData;
    const xbool Success = ui_dialog::Create( UserID, pManager, pDialogTem, Position, pParent, Flags );

    SetLabel( xwstring( "MULTIPLAYER" ) );
    m_pButtonJoin        = (ui_button*)FindChildByID( IDC_ONLINE_JOIN         );
    m_pButtonHost        = (ui_button*)FindChildByID( IDC_ONLINE_HOST         );
    m_pButtonEditProfile = (ui_button*)FindChildByID( IDC_ONLINE_EDIT_PROFILE );
    m_pButtonSignOut     = (ui_button*)FindChildByID( IDC_ONLINE_SIGN_OUT     );
    m_pNavText           = (ui_text*)  FindChildByID( IDC_ONLINE_NAV_TEXT     );
    m_pPopUp             = NULL;
    m_PopUpResult        = DLG_POPUP_IDLE;
    m_CurrHL             = -1;

    // Hidden until the dialog has grown to its size (OnUpdate)
    for( s32 i = 0; i < ONLINE_BUTTONS; i++ )
        FindChildByID( s_MainControls[i].ControlID )->SetFlag( ui_win::WF_VISIBLE, FALSE );

    xwstring NavText( g_StringTableMgr( "ui", "IDS_NAV_SELECT" ) );
    NavText += g_StringTableMgr( "ui", "IDS_NAV_BACK" );
    m_pNavText->SetLabel( NavText );
    m_pNavText->SetFlag( ui_win::WF_VISIBLE, FALSE );
    m_pNavText->SetLabelFlags( ui_font::h_center|ui_font::v_top|ui_font::is_help_text );
    m_pNavText->UseSmallText( TRUE );

    m_CurrentControl = g_StateMgr.GetCurrentControl();      // the line chosen last time
    if( (m_CurrentControl == -1) || (GotoControl( m_CurrentControl ) == NULL) )
    {
        m_CurrentControl = IDC_ONLINE_JOIN;
        GotoControl( (ui_control*)m_pButtonJoin );
    }

    InitScreenScaling( Position );
    m_State = DIALOG_STATE_ACTIVE;
    return Success;
}

void dlg_online_main::Destroy( void )
{
    ui_dialog::Destroy();
    g_UiMgr->ResetScreenWipe();
}

void dlg_online_main::Render( s32 ox, s32 oy )
{
    RenderPanel( m_CurrPos );
    ui_dialog::Render( ox, oy );
    g_UiMgr->RenderGlowBar();
}

//==============================================================================

void dlg_online_main::OnPadSelect( ui_win* pWin )
{
    if( (m_State != DIALOG_STATE_ACTIVE) || m_pPopUp )
        return;

    if( pWin == (ui_win*)m_pButtonSignOut )
    {
        OnPadBack( pWin );
        return;
    }

    if     ( pWin == (ui_win*)m_pButtonJoin ) m_CurrentControl = IDC_ONLINE_JOIN;
    else if( pWin == (ui_win*)m_pButtonHost ) m_CurrentControl = IDC_ONLINE_HOST;
    else if( pWin == (ui_win*)m_pButtonEditProfile )
    {
        g_StateMgr.InitPendingProfile( 0 );
        m_CurrentControl = IDC_ONLINE_EDIT_PROFILE;
    }
    else return;

    g_AudioMgr.Play( "Select_Norm" );
    m_State = DIALOG_STATE_SELECT;
}

void dlg_online_main::OnPadBack( ui_win* pWin )
{
    (void)pWin;
    if( (m_State != DIALOG_STATE_ACTIVE) || m_pPopUp )
        return;

    // Leaving closes the connection: ask first, as the original does
    xwstring NavText( g_StringTableMgr( "ui", "IDS_NAV_YES" ) );
    NavText += g_StringTableMgr( "ui", "IDS_NAV_NO" );
    m_pNavText->SetFlag( ui_win::WF_VISIBLE, FALSE );
    m_pPopUp = OpenPopup( m_UserID );
    m_pPopUp->Configure( g_StringTableMgr( "ui", "IDS_NETWORK_POPUP" ), TRUE, TRUE, FALSE,
                         g_StringTableMgr( "ui", "IDS_ONLINE_DISCONNECT" ), NavText, &m_PopUpResult );
    g_AudioMgr.Play( "Select_Norm" );
}

//==============================================================================

void dlg_online_main::OnUpdate( ui_win* pWin, f32 DeltaTime )
{
    (void)pWin;

    if( g_UiMgr->IsScreenScaling() && !UpdateScreenScaling( DeltaTime ) )
    {
        for( s32 i = 0; i < ONLINE_BUTTONS; i++ )
            FindChildByID( s_MainControls[i].ControlID )->SetFlag( ui_win::WF_VISIBLE, TRUE );
        m_pNavText->SetFlag( ui_win::WF_VISIBLE, TRUE );

        ui_control* pControl = GotoControl( m_CurrentControl );
        if( pControl )
        {
            pControl->SetFlag( WF_HIGHLIGHT, TRUE );
            g_UiMgr->SetScreenHighlight( pControl->GetPosition() );
        }
    }
    g_UiMgr->UpdateGlowBar( DeltaTime );

    for( s32 i = 0; i < ONLINE_BUTTONS; i++ )
    {
        ui_win* pButton = FindChildByID( s_MainControls[i].ControlID );
        if( pButton->GetFlags( WF_HIGHLIGHT ) )
        {
            g_UiMgr->SetScreenHighlight( pButton->GetPosition() );
            if( (i != m_CurrHL) && (m_CurrHL != -1) )
                g_AudioMgr.Play( "Cusor_Norm" );
            m_CurrHL = i;
            break;
        }
    }

    if( m_pPopUp && (m_PopUpResult != DLG_POPUP_IDLE) )     // the message box has closed itself
    {
        m_pPopUp = NULL;
        if( m_PopUpResult == DLG_POPUP_YES )
            m_State = DIALOG_STATE_BACK;
        else
            m_pNavText->SetFlag( ui_win::WF_VISIBLE, TRUE );
    }
}
