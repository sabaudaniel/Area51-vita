//==============================================================================
//  MatchMgr_Vita.cpp -- match manager for a local network, and the headset
//
//  The Xbox finds matches with Xbox Live, the PS2 with GameSpy; both are gone.
//  What still works is the way of the Xbox's system link: the player who looks
//  for a match asks everyone on the network (broadcast), and each host answers
//  with the name, map and players of its match. No server, no accounts.
//
//  Joining and playing are the game's own code (GameServer, GameClient,
//  ConnMgr). This file only says where the host is and how the login went.
//  The rest of match_mgr is shared code (MatchMgr_Common.cpp).
//
//  Packets here can come from anyone on the network, so every length, count
//  and text is checked before use. The Xbox left that to Xbox Live's encryption.
//==============================================================================

#include "x_files.hpp"
#include "e_Network.hpp"
#include "NetworkMgr/MatchMgr.hpp"
#include "NetworkMgr/NetworkMgr.hpp"
#include "NetworkMgr/GameMgr.hpp"
#include "NetworkMgr/ServerVersion.hpp"
#include "NetworkMgr/Voice/Headset.hpp"
#include "Configuration/GameConfig.hpp"
#include "vita_log.hpp"

extern s32 g_ServerVersion;             // NetworkMgr.cpp

//=================================== Locals ===================================

#define SEARCH_SECONDS      4.0f        // how long the Join screen says it is searching: two requests
#define MAX_SERVERS         32          // a full list ignores more answers
#define DETAILS_INTERVAL    1.0f        // seconds between two requests for a match's player list
#define GAME_TYPE_SHIFT     24          // the answer has no field for the game type: it goes in Flags, whose top byte is free

static f32      s_SearchTime    = 0.0f;
static s32      s_DetailsWanted = -1;   // entry of the server list whose players are wanted, -1 none
static xbool    s_DetailsReady  = FALSE;
static f32      s_DetailsTimeout = 0.0f;

//==============================================================================
//  Text from a packet: always ends, whatever the sender wrote

template< class T, s32 N >
static void CopyText( T (&Dest)[N], const T (&Source)[N] )
{
    x_memcpy( Dest, Source, sizeof(Dest) );
    Dest[N-1] = 0;
}

static s8 ToS8( s32 Value )             // the answer keeps small numbers in one byte
{
    return (s8)MINMAX( 0, Value, 127 );
}

//=================================== Set up ===================================

xbool match_mgr::Init( net_socket& Local, const net_address Broadcast )
{
    m_pSocket                = &Local;
    m_BroadcastAddress       = Broadcast;
    m_Initialized            = TRUE;
    m_PendingAcquisitionMode = ACQUIRE_INVALID;
    m_LookupTimeout          = 0.0f;
    m_PingIndex              = 0;
    m_LocalIsServer          = FALSE;
    x_memset( m_PingSendTimes, 0, sizeof(m_PingSendTimes) );

    // Who we are for this session (see net_GetSystemId). The Xbox used the Xbox Live
    // account. The auth status stays "disconnected": other screens offer Xbox Live
    // features (friends, voice) when it says "connected".
    const s32 SystemId = net_GetSystemId();
    SetUniqueId( (const byte*)&SystemId, sizeof(SystemId) );
    for( s32 i = 0; i < NET_MAX_PER_CLIENT; i++ )
        m_PlayerIdentifier[i] = ((u64)(u32)SystemId << 32) | (u32)(i + 1);

    ResetServerList();
    s_DetailsWanted = -1;
    SetState( MATCH_IDLE );
    return TRUE;
}

//=================================== States ===================================
//  The Xbox walks through a dozen states because each one waits for Xbox Live.
//  Here nothing has to wait, so a request goes straight to the state it ends in.

void match_mgr::SetState( match_mgr_state Mode )
{
    switch( Mode )
    {
    case MATCH_BECOME_SERVER:
        g_ActiveConfig.SetRemoteAddress( m_pSocket->GetAddress() );
        vita_log( VB_INFO, "match: hosting, map %d, up to %d players",
                  (int)g_ActiveConfig.GetLevelID(), (int)g_ActiveConfig.GetMaxPlayerCount() );
        // fall through
    case MATCH_VALIDATE_SERVER_NAME:
    case MATCH_REGISTER_SERVER:
    case MATCH_UPDATE_SERVER:           // a new map: the answers read the active configuration anyway
        m_LocalIsServer = TRUE;
        SetConnectStatus( MATCH_CONN_CONNECTED );
        Mode = MATCH_SERVER_ACTIVE;
        break;

    case MATCH_UNREGISTER_SERVER:
    case MATCH_IDLE:
        if( (m_State == MATCH_SERVER_ACTIVE) || (m_State == MATCH_CLIENT_ACTIVE) )
            SetConnectStatus( MATCH_CONN_DISCONNECTED );
        m_LocalIsServer = FALSE;
        Mode = MATCH_IDLE;              // state_mgr waits for it before it leaves a match
        break;

    case MATCH_ACQUIRE_SERVERS:
        ResetServerList();
        SetConnectStatus( MATCH_CONN_ACQUIRING_SERVERS );
        s_SearchTime    = 0.0f;
        s_DetailsWanted = -1;           // it is an index into the list
        m_LookupTimeout = 0.0f;
        break;

    case MATCH_LOGIN:
        m_LocalIsServer = FALSE;
        SetConnectStatus( MATCH_CONN_CONNECTING );
        g_NetworkMgr.BeginLogin();
        break;

    default:
        break;
    }
    m_State = Mode;
}

//==============================================================================

void match_mgr::Update( f32 DeltaTime )
{
    // Before the socket check: a lost connection closes the socket, and the login has to hear of it
    if( (m_State == MATCH_LOGIN) && g_NetworkMgr.IsClient() )
    {
        if( g_NetworkMgr.IsLoggedIn() )
        {
            vita_log( VB_INFO, "match: joined" );
            m_State = MATCH_CLIENT_ACTIVE;
            SetConnectStatus( MATCH_CONN_CONNECTED );
        }
        else if( g_ActiveConfig.GetExitReason() != GAME_EXIT_CONTINUE )
        {
            vita_log( VB_INFO, "match: could not join: %s", GetExitReasonName( g_ActiveConfig.GetExitReason() ) );
            m_State = MATCH_IDLE;
            SetConnectStatus( MATCH_CONN_DISCONNECTED );
        }
    }

    if( (m_pSocket == NULL) || m_pSocket->IsEmpty() )
        return;

    if( (m_PendingAcquisitionMode == ACQUIRE_SERVERS) && ((m_State == MATCH_IDLE) || (m_State == MATCH_ACQUIRE_SERVERS)) )
    {
        m_PendingAcquisitionMode = ACQUIRE_INVALID;
        SetState( MATCH_ACQUIRE_SERVERS );
    }

    if( m_State == MATCH_ACQUIRE_SERVERS )
    {
        s_SearchTime += DeltaTime;
        LocalLookups( DeltaTime );
    }

    if( (s_DetailsWanted >= 0) && !s_DetailsReady )
    {
        s_DetailsTimeout -= DeltaTime;
        const server_info* pServer = (s_DetailsWanted < GetServerCount()) ? GetServerInfo( s_DetailsWanted ) : NULL;
        if( pServer && (s_DetailsTimeout <= 0.0f) )
        {
            net_extended_lookup_request Request;
            x_memset( &Request, 0, sizeof(Request) );
            Request.Type     = NET_PKT_EXTENDED_LOOKUP_REQUEST;
            Request.Owner    = s_DetailsWanted;
            s_DetailsTimeout = DETAILS_INTERVAL;
            m_pSocket->Send( pServer->Remote, &Request, sizeof(Request) );
        }
    }
}

//================================ Finding a match =============================

void match_mgr::StartAcquisition( match_acquire AcquisitionMode )
{
    m_PendingAcquisitionMode = AcquisitionMode;     // Update() starts it
    s_SearchTime             = 0.0f;
}

xbool match_mgr::IsAcquireComplete( void )
{
    // The search goes on after this, so that new matches keep appearing
    return s_SearchTime >= SEARCH_SECONDS;
}

//==============================================================================

void match_mgr::LocalLookups( f32 DeltaTime )
{
    m_LookupTimeout -= DeltaTime;
    if( m_LookupTimeout <= 0.0f )
    {
        m_LookupTimeout = LOOKUP_RETRY_INTERVAL;
        SendLookup( m_BroadcastAddress );
    }
}

xbool match_mgr::SendLookup( net_address& Remote )
{
    net_lookup_request Request;
    x_memset( &Request, 0, sizeof(Request) );

    // The host sends the index back, and the time in between is the ping
    m_PingIndex = (m_PingIndex + 1) % MAX_PING_OUTSTANDING;
    m_PingSendTimes[ m_PingIndex ] = x_GetTime();

    Request.Type      = NET_PKT_LOOKUP_REQUEST;
    Request.Version   = g_ServerVersion;
    Request.PingIndex = (s16)m_PingIndex;
    return m_pSocket->Send( Remote, &Request, sizeof(Request) );
}

f32 match_mgr::GetPingTime( s32 Index )
{
    return x_TicksToMs( x_GetTime() - m_PingSendTimes[ (u32)Index % MAX_PING_OUTSTANDING ] );
}

//==============================================================================
//  The choices of the Join screen's filter. Xbox Live's server applied them.
//  Voice is left out: the Vita has none, so that choice would hide every match.

static xbool IsWanted( const server_info& Info, s32 GameType, s32 MinPlayers, s32 MutationMode, s32 Password )
{
    if( (GameType != -1) && (GameType != GAME_MP) && (GameType != Info.GameTypeID) )
        return FALSE;
    if( (MinPlayers != -1) && (Info.Players < MinPlayers) )
        return FALSE;
    if( (MutationMode != -1) && (MutationMode != Info.MutationMode) )
        return FALSE;
    if( (Password != -1) && ((Password != 0) != ((Info.Flags & SERVER_HAS_PASSWORD) != 0)) )
        return FALSE;
    return TRUE;
}

//==============================================================================

void match_mgr::AppendServer( const net_address& Remote, const net_lookup_response& Response )
{
    if( (Response.Version != g_ServerVersion) || (Response.MaxPlayers < 2) || (Response.MaxPlayers > NET_MAX_PLAYERS) )
        return;

    server_info Info;
    x_memset( &Info, 0, sizeof(Info) );
    Info.Remote          = Remote;
    Info.External        = Remote;      // the Join screen sorts by it
    Info.Version         = Response.Version;
    Info.PingDelay       = GetPingTime( Response.PingIndex );
    Info.Players         = MINMAX( 0, Response.CurrentPlayers, Response.MaxPlayers );
    Info.MaxPlayers      = Response.MaxPlayers;
    Info.Level           = Response.CurrentLevel;
    Info.FragLimit       = Response.FragLimit;
    Info.GameTime        = Response.TimeLimit;
    Info.PercentComplete = MINMAX( 0, Response.Progress, 100 );
    Info.MutationMode    = (mutation_mode)Response.MutationMode;
    Info.GameTypeID      = (game_type)((u32)Response.Flags >> GAME_TYPE_SHIFT);
    Info.Flags           = Response.Flags & ((1 << GAME_TYPE_SHIFT) - 1) & ~SERVER_HAS_BUDDY;
    if( (Info.GameTypeID <= GAME_CAMPAIGN) || (Info.GameTypeID >= GAME_LAST) ||
        !IsWanted( Info, m_FilterGameType, m_FilterMinPlayers, m_FilterMutationMode, m_FilterPassword ) )
        return;
    CopyText( Info.Name,          Response.Name          );
    CopyText( Info.MissionName,   Response.MissionName   );
    CopyText( Info.GameType,      Response.GameType      );
    CopyText( Info.ShortGameType, Response.ShortGameType );

    LockLists();
    const s32 Index = FindServerInfo( Info );
    if( Index >= 0 )
    {
        Info.ID = Index;
        *GetServerInfo( Index ) = Info;
    }
    else if( GetServerCount() < MAX_SERVERS )
    {
        Info.ID = GetServerCount();
        AppendToServerList( Info );
        vita_log( VB_INFO, "match: found one, map %d, %d of %d players", (int)Info.Level, (int)Info.Players, (int)Info.MaxPlayers );
    }
    UnlockLists();
}

//==============================================================================
//  The player list of a match, before joining it (the Players button on the
//  Join screen). NULL until the host has answered; the screen asks every frame.

const extended_info* match_mgr::GetExtendedServerInfo( s32 Index )
{
    if( Index != s_DetailsWanted )
    {
        s_DetailsWanted  = Index;
        s_DetailsReady   = FALSE;
        s_DetailsTimeout = 0.0f;
    }
    return s_DetailsReady ? &m_ExtendedServerInfo : NULL;
}

//=================================== Packets ==================================
//  Gets what the host or client code did not use (NetworkMgr.cpp)

xbool match_mgr::ReceivePacket( net_address& Remote, bitstream& Bitstream )
{
    const s32 Size = Bitstream.GetNBytes();
    if( (m_pSocket == NULL) || (Size < (s32)sizeof(lookup_type)) || (Remote == m_pSocket->GetAddress()) )   // our own broadcast
        return FALSE;

    const net_request& Packet = *(const net_request*)Bitstream.GetDataPtr();

    // Answer only while a match runs: during loading nobody can log in
    const xbool Hosting = m_LocalIsServer && GameMgr.GameInProgress() && (GameMgr.GetGameType() != GAME_CAMPAIGN);

    switch( Packet.LookupRequest.Type )
    {
    case NET_PKT_LOOKUP_REQUEST:
        if( Hosting && (Size >= (s32)sizeof(net_lookup_request)) && (Packet.LookupRequest.Version == g_ServerVersion) )
        {
            const server_info& Config = g_ActiveConfig.GetConfig();
            net_lookup_response Response;
            x_memset( &Response, 0, sizeof(Response) );
            Response.Type           = NET_PKT_LOOKUP_RESPONSE;
            Response.Version        = g_ServerVersion;
            Response.PingIndex      = Packet.LookupRequest.PingIndex;
            Response.CurrentLevel   = (s16)Config.Level;
            Response.CurrentPlayers = ToS8( GameMgr.GetScore().NPlayers );
            Response.MaxPlayers     = ToS8( Config.MaxPlayers );
            Response.MutationMode   = ToS8( Config.MutationMode );
            Response.Progress       = ToS8( (s32)(GameMgr.GetGameProgress() * 100.0f) );
            Response.FragLimit      = ToS8( Config.FragLimit );
            Response.TimeLimit      = ToS8( Config.GameTime );
            Response.Flags          = (Config.Flags & ((1 << GAME_TYPE_SHIFT) - 1)) | ((s32)Config.GameTypeID << GAME_TYPE_SHIFT);
            CopyText( Response.Name,          Config.Name          );
            CopyText( Response.MissionName,   Config.MissionName   );
            CopyText( Response.GameType,      Config.GameType      );
            CopyText( Response.ShortGameType, Config.ShortGameType );
            m_pSocket->Send( Remote, &Response, sizeof(Response) );
        }
        return TRUE;

    case NET_PKT_LOOKUP_RESPONSE:
        if( (m_State == MATCH_ACQUIRE_SERVERS) && (Size >= (s32)sizeof(net_lookup_response)) )
            AppendServer( Remote, Packet.LookupResponse );
        return TRUE;

    case NET_PKT_EXTENDED_LOOKUP_REQUEST:
        if( Hosting && (Size >= (s32)sizeof(net_extended_lookup_request)) )
        {
            const game_score& Score = GameMgr.GetScore();
            net_extended_lookup_response Response;
            x_memset( &Response, 0, sizeof(Response) );
            Response.Type           = NET_PKT_EXTENDED_LOOKUP_RESPONSE;
            Response.PingIndex      = Packet.ExtendedLookupRequest.PingIndex;
            Response.Owner          = Packet.ExtendedLookupRequest.Owner;
            Response.IsTeamBased    = (u8)Score.IsTeamBased;
            Response.ScoreFieldMask = Score.ScoreFieldMask;
            for( s32 t = 0; t < 2; t++ )
                x_strncpy( Response.TeamName[t], Score.Team[t].NName, NET_NAME_LENGTH - 1 );
            s32 n = 0;
            for( s32 i = 0; i < NET_MAX_PLAYERS; i++ )
            {
                if( !Score.Player[i].IsInGame )
                    continue;
                Response.PlayerTeam  [n] = (u8)Score.Player[i].Team;
                Response.PlayerScore [n] = Score.Player[i].Score;
                Response.PlayerDeaths[n] = Score.Player[i].Deaths;
                x_strncpy( Response.PlayerName[n], Score.Player[i].NName, NET_NAME_LENGTH - 1 );
                n++;
            }
            Response.PlayerCount = (u8)n;       // those written: the Xbox sent all connected ones
            m_pSocket->Send( Remote, &Response, sizeof(Response) );
        }
        return TRUE;

    case NET_PKT_EXTENDED_LOOKUP_RESPONSE:
        if( !s_DetailsReady && (s_DetailsWanted >= 0) && (Size >= (s32)sizeof(net_extended_lookup_response)) &&
            (Packet.ExtendedLookupResponse.Owner == s_DetailsWanted) )
        {
            net_extended_lookup_response Response = Packet.ExtendedLookupResponse;
            game_score&                  Score    = m_ExtendedServerInfo.Score;

            x_memset( &Score, 0, sizeof(Score) );
            Score.NPlayers       = MIN( (s32)Response.PlayerCount, NET_MAX_PLAYERS );
            Score.IsTeamBased    = (Response.IsTeamBased != 0);
            Score.ScoreFieldMask = Response.ScoreFieldMask;
            for( s32 t = 0; t < 2; t++ )
            {
                Response.TeamName[t][NET_NAME_LENGTH - 1] = 0;
                x_strcpy ( Score.Team[t].NName, Response.TeamName[t] );
                x_mstrcpy( Score.Team[t].Name,  Response.TeamName[t] );
            }
            for( s32 i = 0; i < Score.NPlayers; i++ )
            {
                Response.PlayerName[i][NET_NAME_LENGTH - 1] = 0;
                Score.Player[i].IsConnected = TRUE;
                Score.Player[i].IsInGame    = TRUE;
                Score.Player[i].Team        = Response.PlayerTeam[i] & 1;      // an index for the list's colours
                Score.Player[i].Score       = Response.PlayerScore[i];
                Score.Player[i].Deaths      = Response.PlayerDeaths[i];
                x_strcpy ( Score.Player[i].NName, Response.PlayerName[i] );
                x_mstrcpy( Score.Player[i].Name,  Response.PlayerName[i] );
            }
            s_DetailsReady = TRUE;
        }
        return TRUE;

    default:
        return FALSE;
    }
}

//================================ Joining a match =============================
//  The login screen (dlg_OnlineLogin.cpp) first looks the host up, waits for
//  "idle and connecting", then logs in. The answer to our search already held
//  the host's address, so the look-up is done at once.

void match_mgr::StartIndirectLookup( void )
{
    game_config::Commit();
    SetState( MATCH_IDLE );
    SetConnectStatus( MATCH_CONN_CONNECTING );
}

void match_mgr::StartLogin( void )
{
    SetState( MATCH_LOGIN );
}

//============================ What needs an online service ====================

void* match_mgr::GetDownloadData( s32& Length )                      { Length = 0; return NULL; }

xbool match_mgr::AddBuddy          ( const buddy_info& Buddy )                 { (void)Buddy; return FALSE; }
xbool match_mgr::DeleteBuddy       ( const buddy_info& Buddy )                 { (void)Buddy; return FALSE; }
xbool match_mgr::InviteBuddy       ( buddy_info& Info )                        { (void)Info;  return FALSE; }
xbool match_mgr::JoinBuddy         ( buddy_info& Info )                        { (void)Info;  return FALSE; }
xbool match_mgr::AnswerBuddyInvite ( buddy_info& Info, buddy_answer Answer )   { (void)Info; (void)Answer; return FALSE; }
void  match_mgr::AnswerBuddyRequest( buddy_info& Info, buddy_answer Answer )   { (void)Info; (void)Answer; }
void  match_mgr::CancelBuddyInvite ( buddy_info& Info )                        { (void)Info; }

xbool match_mgr::IsPlayerMuted   ( u64 Identifier )                  { (void)Identifier; return FALSE; }
void  match_mgr::SetIsPlayerMuted( u64 Identifier, xbool IsMuted )   { (void)Identifier; (void)IsMuted; }
void  match_mgr::SendFeedback    ( u64 Identifier, const char* pName, player_feedback Type ) { (void)Identifier; (void)pName; (void)Type; }

//------------------------------------------------------------------------------
//  Headset: none on the Vita (no voice chat).

void headset::Update         ( f32 DeltaTime ) { (void)DeltaTime; }
void headset::OnHeadsetInsert( void )          { }
void headset::OnHeadsetRemove( void )          { }
