// Host test of vita/src/vita_config_edit.hpp:
//   g++ -I vita/src vita/tests/test_config_edit.cpp -o /tmp/t && /tmp/t
#include "vita_config_edit.hpp"

static int s_Fail = 0;

static void Check( const char* pName, const char* pIn, int Value, const char* pWant )
{
    char Out[256];
    const int n = config_set_int( pIn, "FPSCap", Value, Out, sizeof(Out) );
    const bool bOk = (n == (int)strlen( pWant )) && !strcmp( Out, pWant );
    printf( "%s %s\n", bOk ? "ok  " : "FAIL", pName );
    if( !bOk ) { printf( "  got  [%s]\n  want [%s]\n", n < 0 ? "-1" : Out, pWant ); s_Fail++; }
}

int main( void )
{
    Check( "replace, neighbours kept",  "A = 1\r\nFPSCap = 60\r\nB = 2\r\n", 30, "A = 1\r\nFPSCap = 30\r\nB = 2\r\n" );
    Check( "comment behind it kept",    "FPSCap=60 ; mine\n",         30, "FPSCap=30 ; mine\n" );
    Check( "commented-out line kept",   "# FPSCap = 60\nB = 2\n",     30, "# FPSCap = 60\nB = 2\nFPSCap = 30\n" );
    Check( "longer key is another key", "FPSCapX = 7\n",              30, "FPSCapX = 7\nFPSCap = 30\n" );
    Check( "value missing",             "FPSCap =\r\nB = 2\r\n",      30, "FPSCap =30\r\nB = 2\r\n" );
    Check( "value is not a number",     "FPSCap = fast\n",            30, "FPSCap = 30\n" );
    Check( "no end of line at the end", "B = 2",                      30, "B = 2\r\nFPSCap = 30\r\n" );
    Check( "last line without one",     "B = 2\nFPSCap = 60",         30, "B = 2\nFPSCap = 30" );
    Check( "empty file",                "",                           30, "FPSCap = 30\r\n" );
    Check( "first of two is the one",   "FPSCap = 60\nFPSCap = 60\n", 30, "FPSCap = 30\nFPSCap = 60\n" );
    char Small[8];
    const bool bOk = config_set_int( "FPSCap = 60\n", "FPSCap", 30, Small, sizeof(Small) ) == -1;
    printf( "%s too long is refused\n", bOk ? "ok  " : "FAIL" );
    if( !bOk ) s_Fail++;
    printf( "%d failed\n", s_Fail );
    return s_Fail != 0;
}
