//==============================================================================
//  netlib_vita.cpp -- network system layer (e_Network.hpp, netsocket.hpp)
//
//  UDP over the Vita's Wi-Fi with the system's own socket library (SceNet),
//  for matches on a local network. TCP, dial-up and network configuration
//  files (PS2) are not implemented: nothing on the Vita asks for them.
//
//  Based on a socket layer by HopefulRaspberry5596 (Reddit), from their own Vita
//  port of Area 51 (MIT licence).
//
//  The network starts when the player opens Multiplayer, not at boot: its
//  memory pool would otherwise be missing in the campaign. It then stays
//  started, because SetOnline( FALSE ) only closes the socket (NetworkMgr.cpp).
//
//  The system connects the Wi-Fi when a program sends, and drops it after about
//  two minutes without sending. So this file wakes it, keeps it awake while a
//  host waits for players, and opens the socket again if it broke (sleep mode).
//==============================================================================

#include "x_files.hpp"
#include "e_Network.hpp"

#include <psp2/net/net.h>
#include <psp2/net/netctl.h>
#include <psp2/sysmodule.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/rng.h>
#include <psp2/kernel/threadmgr.h>
#include "vita_log.hpp"

//=================================== Locals ===================================

#define NET_POOL_BYTES      (1024 * 1024)
#define LOOK_INTERVAL       1.0f        // seconds between two looks at the Wi-Fi state
#define LOOKS_UNTIL_DOWN    3           // failed looks in a row that count as a lost connection
#define WAKE_INTERVAL       5.0f        // seconds between two attempts to wake the Wi-Fi
#define KEEP_AWAKE_SECONDS  25.0f       // silence after which one byte goes out
#define ERRORS_UNTIL_REOPEN 60          // failed reads in a row (about a second) that count as a broken socket
#define SMALLEST_PACKET     4           // the game's packets are larger; ours to wake and keep awake are one byte
#define LOST_SOCKET         (-2)        // broken, to be opened again; the engine asserts on BAD_SOCKET

static xbool            s_Ready = FALSE;
static interface_info   s_Info;         // the last state seen; Address 0 = not connected
static s32              s_FailedLooks = 0;
static xbool            s_HaveLooked = FALSE;
static xtick            s_LastLook = 0;
static xbool            s_HaveWoken = FALSE;
static xtick            s_LastWake = 0;
static volatile xbool   s_Waking = FALSE;       // the thread below is running
static xtick            s_LastSend = 0;
static s32              s_ReadErrors = 0;       // in a row

//==============================================================================

static xbool ReadAddress( int Code, const char* pText, SceNetCtlInfo& Info, u32& Address )
{
    SceNetInAddr In;
    if( sceNetCtlInetGetInfo( Code, &Info ) < 0 )
        return FALSE;
    if( sceNetInetPton( SCE_NET_AF_INET, pText, &In ) != 1 )
        return FALSE;
    Address = sceNetNtohl( In.s_addr );     // the engine keeps addresses in host order
    return TRUE;
}

//==============================================================================
//  Sends one byte to everyone on the network, which makes the system connect.
//  On a thread of its own: the call can wait until the Wi-Fi is up, and the
//  menu must not stand still meanwhile. Port 9 is the one for ignored packets.

static int WakeThread( SceSize, void* )
{
    const int Socket = sceNetSocket( "a51_wake", SCE_NET_AF_INET, SCE_NET_SOCK_DGRAM, SCE_NET_IPPROTO_UDP );
    int       Result = Socket;
    if( Socket >= 0 )
    {
        const int        On   = 1;
        const char       Byte = 0;
        SceNetSockaddrIn To;
        x_memset( &To, 0, sizeof(To) );
        To.sin_len         = sizeof(To);
        To.sin_family      = SCE_NET_AF_INET;
        To.sin_port        = sceNetHtons( 9 );
        To.sin_addr.s_addr = sceNetHtonl( SCE_NET_INADDR_BROADCAST );
        sceNetSetsockopt( Socket, SCE_NET_SOL_SOCKET, SCE_NET_SO_BROADCAST, &On, sizeof(On) );
        Result = sceNetSendto( Socket, &Byte, sizeof(Byte), 0, (const SceNetSockaddr*)&To, sizeof(To) );
        sceNetSocketClose( Socket );
    }
    vita_log( VB_INFO, "net: tried to wake the Wi-Fi (0x%08X)", (unsigned)Result );
    s_Waking = FALSE;
    return sceKernelExitDeleteThread( 0 );
}

static void WakeWiFi( void )
{
    if( s_Waking || (s_HaveWoken && (x_TicksToSec( x_GetTime() - s_LastWake ) < WAKE_INTERVAL)) )
        return;
    s_HaveWoken = TRUE;
    s_LastWake  = x_GetTime();
    s_Waking    = TRUE;
    const SceUID Thread = sceKernelCreateThread( "a51_net_wake", WakeThread, 100, 0x4000, 0, 0, NULL );
    if( (Thread < 0) || (sceKernelStartThread( Thread, 0, NULL ) < 0) )
    {
        if( Thread >= 0 )
            sceKernelDeleteThread( Thread );
        s_Waking = FALSE;
    }
}

//==============================================================================
//  The network manager asks for the state every frame. That is a system call,
//  so look once a second; and one failed look must not end a match.

static void LookAtInterface( void )
{
    if( s_HaveLooked && (x_TicksToSec( x_GetTime() - s_LastLook ) < LOOK_INTERVAL) )
        return;
    s_HaveLooked = TRUE;
    s_LastLook   = x_GetTime();

    SceNetCtlInfo Info;
    u32           Address = 0;
    if( !ReadAddress( SCE_NETCTL_INFO_GET_IP_ADDRESS, Info.ip_address, Info, Address ) || (Address == 0) )
    {
        if( s_FailedLooks == 0 )
        {
            int       State  = -1;      // 0 disconnected, 1 connecting, 2 getting an address, 3 connected
            const int Result = sceNetCtlInetGetState( &State );
            vita_log( VB_INFO, "net: no address, Wi-Fi state %d (0x%08X)", State, (unsigned)Result );
        }
        if( ++s_FailedLooks >= LOOKS_UNTIL_DOWN )
            x_memset( &s_Info, 0, sizeof(s_Info) );
        WakeWiFi();
        return;
    }

    u32 Netmask = 0xFFFFFF00;               // what nearly every home network uses
    if( !ReadAddress( SCE_NETCTL_INFO_GET_NETMASK, Info.netmask, Info, Netmask ) )
        Netmask = 0xFFFFFF00;

    if( s_Info.Address == 0 )
        vita_log( VB_INFO, "net: connected to the local network" );
    s_FailedLooks      = 0;
    s_Info.Address     = (s32)Address;
    s_Info.Netmask     = (s32)Netmask;
    s_Info.Broadcast   = (s32)(Address | ~Netmask);
    s_Info.IsAvailable = TRUE;
}

//================================ Start and stop ==============================

void sys_net_Init( void )
{
    if( s_Ready )
        return;

    int Result = sceSysmoduleLoadModule( SCE_SYSMODULE_NET );
    if( Result < 0 )
    {
        vita_log( VB_INFO, "net: the network module did not load (0x%08X)", (unsigned)Result );
        return;
    }

    void* pPool = NULL;
    const SceUID Block = sceKernelAllocMemBlock( "a51_net", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, NET_POOL_BYTES, NULL );
    if( (Block < 0) || (sceKernelGetMemBlockBase( Block, &pPool ) < 0) )
    {
        vita_log( VB_INFO, "net: no memory for the network (0x%08X)", (unsigned)Block );
        if( Block >= 0 )
            sceKernelFreeMemBlock( Block );
        return;
    }

    SceNetInitParam Param;
    Param.memory = pPool;
    Param.size   = NET_POOL_BYTES;
    Param.flags  = 0;
    Result = sceNetInit( &Param );
    if( Result < 0 )
    {
        sceKernelFreeMemBlock( Block );
        if( Result != (int)SCE_NET_ERROR_EBUSY )        // busy: already started, usable
        {
            vita_log( VB_INFO, "net: sceNetInit failed (0x%08X)", (unsigned)Result );
            return;
        }
    }

    Result = sceNetCtlInit();                           // fails when already started; the state is readable then
    vita_log( VB_INFO, "net: started (sceNetCtlInit 0x%08X)", (unsigned)Result );
    s_Ready = TRUE;
}

void  sys_net_Kill( void )              { }             // stays started, see the top of the file
xbool net_IsInited( void )              { return s_Ready; }
void  net_ActivateConfig( xbool on )    { (void)on; }

//==============================================================================

void net_GetInterfaceInfo( s32 ID, interface_info& Info )
{
    if( s_Ready && (ID <= 0) )              // one interface: Wi-Fi
    {
        LookAtInterface();
        Info = s_Info;
        return;
    }
    x_memset( &Info, 0, sizeof(Info) );
    Info.IsAvailable = FALSE;
}

//==============================================================================
//  Tells consoles apart (kick and ban). Random on purpose: the hardware address
//  would do too, but it would give away the console to everyone in the match.

s32 net_GetSystemId( void )
{
    s32 ID = 0;
    if( (sceKernelGetRandomNumber( &ID, sizeof(ID) ) < 0) || (ID == 0) )
        ID = (s32)x_GetTime() | 1;
    return ID;
}

//=================================== Sockets ==================================

static int OpenSocket( s32 Port, s32 Flags )
{
    const int Socket = sceNetSocket( "a51_game", SCE_NET_AF_INET, SCE_NET_SOCK_DGRAM, SCE_NET_IPPROTO_UDP );
    if( Socket < 0 )
    {
        vita_log( VB_INFO, "net: no socket (0x%08X)", (unsigned)Socket );
        return LOST_SOCKET;
    }

    // Never wait for a packet: the game reads what is there once a frame
    const int On = 1;
    if( (Flags & NET_FLAGS_BLOCKING) == 0 )
        sceNetSetsockopt( Socket, SCE_NET_SOL_SOCKET, SCE_NET_SO_NBIO, &On, sizeof(On) );
    if( Flags & NET_FLAGS_BROADCAST )
        sceNetSetsockopt( Socket, SCE_NET_SOL_SOCKET, SCE_NET_SO_BROADCAST, &On, sizeof(On) );

    // Only the port asked for. The Xbox tries the next ones when it is taken, but
    // the search for matches asks this port, so on another one nobody finds the host.
    SceNetSockaddrIn Address;
    x_memset( &Address, 0, sizeof(Address) );
    Address.sin_len         = sizeof(Address);
    Address.sin_family      = SCE_NET_AF_INET;
    Address.sin_port        = sceNetHtons( (u16)Port );
    Address.sin_addr.s_addr = sceNetHtonl( SCE_NET_INADDR_ANY );
    const int Result = sceNetBind( Socket, (const SceNetSockaddr*)&Address, sizeof(Address) );
    if( Result < 0 )
    {
        vita_log( VB_INFO, "net: port %d is not available (0x%08X)", (int)Port, (unsigned)Result );
        sceNetSocketClose( Socket );
        return LOST_SOCKET;
    }

    s_ReadErrors = 0;
    s_LastSend   = x_GetTime();
    return Socket;
}

//==============================================================================

xbool net_socket::Bind( s32 StartPort, s32 Flags )
{
    if( !s_Ready || (Flags & (NET_FLAGS_TCP | NET_FLAGS_VDP)) || (StartPort <= 0) || (StartPort > 65535) )
        return FALSE;

    LookAtInterface();
    if( s_Info.Address == 0 )
        return FALSE;

    const int Socket = OpenSocket( StartPort, Flags );
    if( Socket < 0 )
        return FALSE;

    Clear();
    m_Socket = Socket;
    m_Flags  = Flags;
    m_Address.Setup( s_Info.Address, StartPort );
    vita_log( VB_INFO, "net: socket open on port %d", (int)StartPort );
    return TRUE;
}

//==============================================================================

void net_socket::Close( void )
{
    if( m_Socket >= 0 )
        sceNetSocketClose( m_Socket );
    Clear();
    m_Address.Clear();      // Clear() leaves it, and IsEmpty() looks at the address
}

//==============================================================================

static void KeepAwake( net_socket& Local )
{
    if( !(Local.GetFlags() & NET_FLAGS_BROADCAST) || (s_Info.Address == 0) ||
        (x_TicksToSec( x_GetTime() - s_LastSend ) < KEEP_AWAKE_SECONDS) )
        return;

    static s32        s_Logged = 0;
    const char        Byte = 0;
    const net_address Everyone( s_Info.Broadcast, Local.GetPort() );
    sys_net_Send( Local, Everyone, &Byte, sizeof(Byte) );
    if( s_Logged++ < 3 )
        vita_log( VB_INFO, "net: sent a byte to keep the Wi-Fi awake" );
}

//  After sleep mode every read can fail for good. An open socket with nothing
//  to read also returns an error, but always the same one (EAGAIN).
static void ReadFailed( s32& Socket, s32 Port, s32 Flags, int Error )
{
    static s32 s_Logged = 0;
    if( Error == (int)SCE_NET_ERROR_EAGAIN )
    {
        s_ReadErrors = 0;
        return;
    }
    if( (s_ReadErrors == 0) && (s_Logged++ < 10) )
        vita_log( VB_INFO, "net: reading failed (0x%08X)", (unsigned)Error );
    if( (++s_ReadErrors < ERRORS_UNTIL_REOPEN) || (s_Info.Address == 0) )
        return;

    s_ReadErrors = 0;
    if( Socket >= 0 )
        sceNetSocketClose( Socket );
    Socket = OpenSocket( Port, Flags );
    if( Socket >= 0 )
        vita_log( VB_INFO, "net: socket opened again" );
}

//==============================================================================

xbool sys_net_Receive( net_socket& Local, net_address& Remote, void* pBuffer, s32& BufferSize )
{
    const s32        Room = BufferSize;
    SceNetSockaddrIn From;
    int              Size;

    BufferSize = 0;
    if( Local.m_Socket == BAD_SOCKET )
        return FALSE;

    KeepAwake( Local );
    do
    {
        unsigned int FromSize = sizeof(From);
        Size = sceNetRecvfrom( Local.m_Socket, pBuffer, (unsigned)Room, 0, (SceNetSockaddr*)&From, &FromSize );
    }
    while( (Size >= 0) && (Size < SMALLEST_PACKET) );   // another console keeping awake
    if( Size < 0 )
    {
        ReadFailed( Local.m_Socket, Local.GetPort(), Local.m_Flags, Size );
        return FALSE;
    }

    s_ReadErrors = 0;
    Remote.Setup( (s32)sceNetNtohl( From.sin_addr.s_addr ), (s32)sceNetNtohs( From.sin_port ) );
    BufferSize = Size;
    return TRUE;
}

//==============================================================================
//  A packet that cannot be sent is a lost packet: the connection manager
//  sends again what matters. Log the first failures only.

void sys_net_Send( net_socket& Local, const net_address& Remote, const void* pBuffer, s32 BufferSize )
{
    static s32 s_Failures = 0;

    if( Local.m_Socket < 0 )
        return;
    s_LastSend = x_GetTime();

    SceNetSockaddrIn To;
    x_memset( &To, 0, sizeof(To) );
    To.sin_len         = sizeof(To);
    To.sin_family      = SCE_NET_AF_INET;
    To.sin_port        = sceNetHtons( (u16)Remote.GetPort() );
    To.sin_addr.s_addr = sceNetHtonl( (u32)Remote.GetIP() );

    const int Result = sceNetSendto( Local.m_Socket, pBuffer, (unsigned)BufferSize, 0, (const SceNetSockaddr*)&To, sizeof(To) );
    if( (Result < 0) && (s_Failures < 10) )
    {
        s_Failures++;
        vita_log( VB_INFO, "net: a packet of %d bytes was not sent (0x%08X)", (int)BufferSize, (unsigned)Result );
    }
}
