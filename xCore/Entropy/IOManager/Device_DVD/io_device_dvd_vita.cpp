//==============================================================================
//
//  io_device_dvd_vita.cpp
//
//  The Vita's "DVD" device: the game's DFS archives on the memory card, read
//  with sceIo. Modelled on the PC device (io_device_dvd_pc.cpp), which reads
//  the same archives from a folder with stdio.
//
//  Reads are synchronous and complete in the io_mgr dispatcher thread, as on
//  the PC: the dispatcher already runs the request queue off the game thread,
//  so the game never blocks on the card.
//
//==============================================================================

#include "x_target.hpp"

#if !defined(TARGET_VITA)
#error This is not for this target platform. Check dependancy rules.
#endif

#include "../io_mgr.hpp"
#include "../io_filesystem.hpp"
#include "x_memory.hpp"
#include "x_math.hpp"
#include "io_device_dvd.hpp"

#include <psp2/io/fcntl.h>
#include <psp2/kernel/threadmgr.h>
#include "vita_log.hpp"

//==============================================================================
//  Defines
//==============================================================================

// Where the game data lives on the card (README.md, How to install).
#define VITA_DATA_PREFIX    "ux0:data/area51/game/"

// Reads are split into pieces of this size, each a separate card request.
// Upstream's 32 KB (sized for a DVD drive) gave 6.5 MiB/s on the card in run 6:
// the per-request cost dominated. 256 KB costs 224 KB more RAM.
#define CDROM_CACHE_SIZE    (256*1024)
#define CDROM_NUM_FILES     (32)
#define CDROM_INFO_SIZE     (32)
#define CDROM_CACHE         ((void*)s_CdromCache)
#define CDROM_FILES         ((void*)s_CdromFiles)
#define CDROM_BUFFER_ALIGN  (64)    // Cortex-A9 cache line is 32 bytes; 64 suits NEON copies too
#define CDROM_OFFSET_ALIGN  (4)
#define CDROM_LENGTH_ALIGN  (32)

//==============================================================================
//  Device data
//==============================================================================

static char           s_CdromCache[ CDROM_CACHE_SIZE ] __attribute__((aligned(CDROM_BUFFER_ALIGN)));
static io_device_file s_CdromFiles[ CDROM_NUM_FILES ];

io_device::device_data s_DeviceData =
{
    "Vita card",        // Name
    TRUE,               // IsSupported
    TRUE,               // IsReadable
    FALSE,              // IsWriteable
    CDROM_CACHE_SIZE,   // CacheSize
    CDROM_BUFFER_ALIGN, // BufferAlign
    CDROM_OFFSET_ALIGN, // OffsetAlign
    CDROM_LENGTH_ALIGN, // LengthAlign
    CDROM_NUM_FILES,    // NumFiles
    CDROM_INFO_SIZE,    // InfoSize
    CDROM_CACHE,        // pCache
    CDROM_FILES         // pFilesBuffer
};

//==============================================================================

static void ReadCallback( xbool Success )
{
    g_IODeviceDVD.EnterCallback();
    ProcessEndOfRequest( &g_IODeviceDVD, Success ? io_request::COMPLETED : io_request::FAILED );
    g_IODeviceDVD.LeaveCallback();
}

//==============================================================================
//  Engine paths use '\' (Xbox and PC); sceIo wants '/'. Repeated separators
//  collapse to one, as on the other platforms.

void io_device_dvd::CleanFilename( char* pClean, const char* pFilename )
{
    ASSERT( x_strlen(pFilename) + x_strlen(m_Prefix) < IO_DEVICE_FILENAME_LIMIT );

    x_strcpy( pClean, m_Prefix );
    pClean += x_strlen( pClean );

    while( *pFilename )
    {
        if( (*pFilename == '\\') || (*pFilename == '/') )
        {
            *pClean++ = '/';
            pFilename++;
            while( *pFilename && ((*pFilename == '\\') || (*pFilename == '/')) )
                pFilename++;
        }
        else
        {
            *pClean++ = *pFilename++;
        }
    }
    *pClean = 0;
}

//==============================================================================

void io_device_dvd::Init( void )
{
    io_device::Init();
    x_strcpy( m_Prefix, VITA_DATA_PREFIX );
}

//==============================================================================

void io_device_dvd::Kill( void )
{
    io_device::Kill();
}

//==============================================================================

io_device::device_data* io_device_dvd::GetDeviceData( void )
{
    return &s_DeviceData;
}

//==============================================================================
//  The button icons come with the VPK; everything else is on the card.

static const char* IconArchive( const char* pFilename )
{
    if( x_stricmp( pFilename, "VITA.DFS" ) == 0 )   return "app0:VITA.DFS";
    if( x_stricmp( pFilename, "VITA.000" ) == 0 )   return "app0:VITA.000";
    return NULL;
}

//==============================================================================
//  Waits before each new try, 4 s in all. The short ones are for a valid read that
//  fails once and works the next moment (seen twice on 2026-12-26, both times a 64 KB
//  piece of a sound stream whose data on the card was good). The long ones give the
//  card time to come back after the console slept. The other reads wait meanwhile.

static const s32 s_WaitMS[] = { 2, 20, 100, 300, 600, 1000, 1000, 1000 };
static const s32 s_nWaits   = sizeof(s_WaitMS) / sizeof(s_WaitMS[0]);

//==============================================================================
//  A file that is not there is a normal answer (the engine asks for optional
//  files), so only other errors are tried again.

static SceUID OpenWithRetry( const char* pPath )
{
    for( s32 i = 0; ; i++ )
    {
        const SceUID fd = sceIoOpen( pPath, SCE_O_RDONLY, 0 );
        if( (fd >= 0) || ((u32)fd == 0x80010002) || ((u32)fd == 0x80010014) )   // ENOENT, ENOTDIR
            return fd;

        vita_log( VB_INFO, "card open FAILED: %s, try %d of %d: returned 0x%08X",
                  pPath, (int)i + 1, (int)s_nWaits + 1, (unsigned)fd );
        if( i == s_nWaits )
            return fd;
        sceKernelDelayThread( s_WaitMS[i] * 1000 );
    }
}

//==============================================================================
//  The card's FAT filesystem ignores case, so the engine's upper-case archive
//  names match whatever case the files were copied with.

xbool io_device_dvd::PhysicalOpen( const char* pFilename, io_device_file* pFile, open_flags OpenFlags )
{
    (void)OpenFlags;
    char CleanFile[IO_DEVICE_FILENAME_LIMIT];
    CleanFilename( CleanFile, pFilename );

    const char* pIcons = IconArchive( pFilename );
    SceUID fd = OpenWithRetry( pIcons ? pIcons : CleanFile );
    if( fd < 0 )
        return FALSE;

    pFile->Handle = (void*)fd;
    pFile->Length = (s32)sceIoLseek( fd, 0, SCE_SEEK_END );
    return TRUE;
}

//==============================================================================
//  When the console sleeps, every open file stops working for good: after waking, reads
//  return 0x80010013 (seen 2026-12-27: broken audio, then a black screen at the next
//  level). So each new try opens the file again first. The old handle stays if that
//  fails: PhysicalClose always has one to close.
//  Only the dispatcher thread reads, and a file with a request is never closed, so
//  nothing else uses pFile->Handle meanwhile.

static xbool ReadWithRetry( io_device_file* pFile, const char* pPath, void* pBuffer, s32 Length, s32 Offset )
{
    for( s32 i = 0; ; i++ )
    {
        const s32 Read = sceIoPread( (SceUID)(s32)pFile->Handle, pBuffer, Length, Offset );
        if( Read == Length )
        {
            if( i > 0 )
                vita_log( VB_INFO, "card read: %s at %d worked on try %d", pPath, (int)Offset, (int)i + 1 );
            return TRUE;
        }

        // Read is an error code (negative), or fewer bytes than asked for.
        vita_log( VB_INFO, "card read FAILED: %s, %d bytes at %d, try %d of %d: returned 0x%08X",
                  pPath, (int)Length, (int)Offset, (int)i + 1, (int)s_nWaits + 1, (unsigned)Read );
        if( i == s_nWaits )
        {
            vita_log_flush();                               // a dev build stops at the caller's ASSERT
            return FALSE;
        }
        sceKernelDelayThread( s_WaitMS[i] * 1000 );

        const SceUID fd = sceIoOpen( pPath, SCE_O_RDONLY, 0 );
        if( fd >= 0 )
        {
            sceIoClose( (SceUID)(s32)pFile->Handle );
            pFile->Handle = (void*)fd;
        }
        else
        {
            vita_log( VB_INFO, "card reopen FAILED: %s: returned 0x%08X", pPath, (unsigned)fd );
        }
    }
}

//==============================================================================
//  sceIoPread reads at an offset without a separate seek, so concurrent reads
//  on one handle cannot race on the file position.

xbool io_device_dvd::PhysicalRead( io_device_file* pFile, void* pBuffer, s32 Length, s32 Offset, s32 AddressSpace )
{
    (void)AddressSpace;
    LogPhysRead( pFile, Length, Offset );

    char CleanFile[IO_DEVICE_FILENAME_LIMIT];
    CleanFilename( CleanFile, pFile->Filename );
    const char* pIcons = IconArchive( pFile->Filename );

    xbool Success = ReadWithRetry( pFile, pIcons ? pIcons : CleanFile, pBuffer, Length, Offset );
    ReadCallback( Success );
    return Success;
}

//==============================================================================

xbool io_device_dvd::PhysicalWrite( io_device_file* pFile, void* pBuffer, s32 Length, s32 Offset, s32 AddressSpace )
{
    (void)pFile; (void)pBuffer; (void)Length; (void)Offset; (void)AddressSpace;
    ASSERT( 0 );    // read-only device
    return FALSE;
}

//==============================================================================

void io_device_dvd::PhysicalClose( io_device_file* pFile )
{
    sceIoClose( (SceUID)(s32)pFile->Handle );
}
