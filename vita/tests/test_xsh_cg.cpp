// Host test for Support/Render/vita_xsh_cg.cpp: translates every Xbox shader
// fragment on its own (pixel fragments after "tex t0..t3", as the stitcher
// puts them) and reports any instruction the translator cannot handle.
// Build and run: vita/scripts/test_xsh_cg.sh [fragment to print]
#include "../../Support/Render/vita_xsh_cg.hpp"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>

static std::string ReadFile( const std::string& path )
{
    FILE* f = fopen( path.c_str(), "rb" );
    if( !f ) return "";
    std::string s;
    char buf[4096];
    size_t n;
    while( (n = fread( buf, 1, sizeof(buf), f )) > 0 ) s.append( buf, n );
    fclose( f );
    return s;
}

int main( int argc, char** argv )
{
    const char* media = argv[1];
    const char* show  = argc > 2 ? argv[2] : NULL;
    DIR* d = opendir( media );
    if( !d ) { printf( "no %s\n", media ); return 2; }
    int ok = 0, bad = 0;
    static char out[65536], err[512];
    while( dirent* e = readdir( d ) )
    {
        std::string name = e->d_name;
        if( name.size() < 5 ) continue;
        std::string ext = name.substr( name.size() - 4 );
        int pixel;
        if( ext == ".vsh" || ext == ".VSH" ) pixel = 0;
        else if( ext == ".psh" || ext == ".PSH" ) pixel = 1;
        else continue;
        std::string src = pixel ? "xps.1.1\ntex t0\ntex t1\ntex t2\ntex t3\n" : "xvs.1.1\n";
        src += ReadFile( std::string( media ) + "/" + name );
        // skinned fragments: v3 is bones; everything else gets the rigid layout.
        // Pixel fragments get the alpha-test and alpha-kill paths too.
        xsh_cg_options opt;
        memset( &opt, 0, sizeof(opt) );
        bool skin = name.compare( 0, 6, "VS0001" ) == 0 || name.compare( 0, 6, "VS0012" ) == 0;
        static const int rigid[4] = { 3, 4, 2, 4 }, skinned[4] = { 3, 4, 4, 2 };
        opt.bgra_v3 = !skin;
        for( int i = 0; i < 4; i++ ) opt.v_size[i] = skin ? skinned[i] : rigid[i];
        opt.alpha_test  = pixel;
        opt.kill_stages = pixel ? 0xF : 0;
        int n = xsh_to_cg( src.c_str(), pixel, &opt, out, sizeof(out), err, sizeof(err) );
        if( n < 0 ) { printf( "FAIL %s: %s\n", name.c_str(), err ); bad++; }
        else ok++;
        // the point light form: rigid vertex fragments with a position, every pixel fragment
        if( n >= 0 && (pixel || name.compare( 0, 6, "VS0000" ) == 0) )
        {
            static char lit[65536];
            opt.point_lights = 3;
            int m = xsh_to_cg( src.c_str(), pixel, &opt, lit, sizeof(lit), err, sizeof(err) );
            bool good = m > n && strstr( lit, "TEXCOORD4" ) &&
                        (pixel ? strstr( lit, "uniform float4 c21;" ) && strstr( lit, "v0.xyz = saturate(v0.xyz + c19.xyz" )
                               : strstr( lit, "xPosL = in_v0.xyz;" ) != NULL) &&
                        !strstr( out, "TEXCOORD4" );
            if( !good ) { printf( "FAIL %s with point lights: %s\n", name.c_str(), m < 0 ? err : "missing parts" ); bad++; }
            if( pixel )     // the one-light form reads the first light only
            {
                static char one[65536];
                opt.point_lights = 1;
                int k = xsh_to_cg( src.c_str(), pixel, &opt, one, sizeof(one), err, sizeof(err) );
                if( k <= n || k >= m || !strstr( one, "uniform float4 c19;" ) || strstr( one, "uniform float4 c17;" ) || strstr( one, "c20.xyz" ) )
                    { printf( "FAIL %s with one point light\n", name.c_str() ); bad++; }
            }
            if( show && *show && name.compare( 0, strlen( show ), show ) == 0 ) printf( "==== %s, point lights\n%s\n", name.c_str(), m < 0 ? "" : lit );
        }
        if( show && *show && name.compare( 0, strlen( show ), show ) == 0 ) printf( "==== %s\n%s\n", name.c_str(), n < 0 ? "" : out );
    }
    closedir( d );
    printf( "%d translated, %d failed\n", ok, bad );
    return bad ? 1 : 0;
}
