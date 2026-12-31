//==============================================================================
//  netlib_vita.cpp -- network system layer (e_Network.hpp, netsocket.hpp)
//
//  UDP over the Vita's Wi-Fi with the system's own socket library (SceNet),
//  for matches on a local network. TCP, dial-up and network configuration
//  files (PS2) are not implemented: nothing on the Vita asks for them.
//
//  Based on a socket layer another Area 51 porter contributed (MIT licence).
//
//  The network starts when the player opens Multiplayer, not at boot: its
//  memory pool would otherwise be missing in the campaign. It then stays
//  started, because SetOnline( FALSE ) only closes the socket (NetworkMgr.cpp).
//==============================================================================

#include "x_files.hpp"
#include "e_Network.hpp"

#include <psp2/net/net.h>
#include <psp2/net/netctl.h>
#include <psp2/sysmodule.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/rng.h>
#include "vita_log.hpp"

//=================================== Locals ===================================

#define NET_POOL_BYTES      (1024 * 1024)
#define LOOK_INTERVAL       1.0f        // seconds between two looks at the Wi-Fi state
#define LOOKS_UNTIL_DOWN    3           // failed looks in a row that count as a lost connection

static xbool            s_Ready = FALSE;
static interface_info   s_Info;         // the last state seen; Address 0 = not connected
static s32              s_FailedLooks = 0;
static xbool            s_HaveLooked = FALSE;
static xtick            s_LastLook = 0;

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

xbool net_socket::Bind( s32 StartPort, s32 Flags )
{
    if( !s_Ready || (Flags & (NET_FLAGS_TCP | NET_FLAGS_VDP)) || (StartPort <= 0) || (StartPort > 65535) )
        return FALSE;

    LookAtInterface();
    if( s_Info.Address == 0 )
        return FALSE;

    const int Socket = sceNetSocket( "a51_game", SCE_NET_AF_INET, SCE_NET_SOCK_DGRAM, SCE_NET_IPPROTO_UDP );
    if( Socket < 0 )
    {
        vita_log( VB_INFO, "net: no socket (0x%08X)", (unsigned)Socket );
        return FALSE;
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
    Address.sin_port        = sceNetHtons( (u16)StartPort );
    Address.sin_addr.s_addr = sceNetHtonl( SCE_NET_INADDR_ANY );
    const int Result = sceNetBind( Socket, (const SceNetSockaddr*)&Address, sizeof(Address) );
    if( Result < 0 )
    {
        vita_log( VB_INFO, "net: port %d is not available (0x%08X)", (int)StartPort, (unsigned)Result );
        sceNetSocketClose( Socket );
        return FALSE;
    }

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
    if( m_Socket != BAD_SOCKET )
        sceNetSocketClose( m_Socket );
    Clear();
    m_Address.Clear();      // Clear() leaves it, and IsEmpty() looks at the address
}

//==============================================================================

xbool sys_net_Receive( net_socket& Local, net_address& Remote, void* pBuffer, s32& BufferSize )
{
    SceNetSockaddrIn From;
    unsigned int     FromSize = sizeof(From);

    const int Size = (Local.m_Socket == BAD_SOCKET) ? -1 :
                     sceNetRecvfrom( Local.m_Socket, pBuffer, (unsigned)BufferSize, 0, (SceNetSockaddr*)&From, &FromSize );
    if( Size <= 0 )         // also "nothing there"; the interface state tells about a lost connection
    {
        BufferSize = 0;
        return FALSE;
    }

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

    if( Local.m_Socket == BAD_SOCKET )
        return;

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
