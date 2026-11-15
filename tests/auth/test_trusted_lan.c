/* Actual auth implementation: explicit LAN mode, peer identities and boundaries. */
#include "auth.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
static uint64_t peer(unsigned a,unsigned b,unsigned c,unsigned d) {
    struct mg_connection connection={0}; struct mg_http_message message={0};
    connection.rem.ip[0]=a; connection.rem.ip[1]=b; connection.rem.ip[2]=c; connection.rem.ip[3]=d;
    return auth_request_principal(&connection,&message,NULL);
}
int main(void) {
    auth_init(); unsetenv("SB_TRUSTED_LAN"); assert(!peer(10,0,0,146));
    setenv("SB_TRUSTED_LAN","1",1);
    assert(peer(10,0,0,146)); assert(peer(10,0,0,146)!=peer(10,0,0,147));
    assert(peer(172,16,0,1)); assert(peer(172,31,255,254)); assert(!peer(172,15,0,1)); assert(!peer(172,32,0,1));
    assert(peer(192,168,0,1)); assert(peer(127,0,0,1));
    assert(!peer(192,0,2,1)); assert(!peer(8,8,8,8)); assert(!peer(0,0,0,0)); assert(!peer(224,0,0,1));
    struct mg_connection connection={0}; struct mg_http_message message={0};
    connection.rem.is_ip6=1; connection.rem.ip[0]=10;
    assert(!auth_request_principal(&connection,&message,NULL));
    assert(!auth_pairing_protected());
    setenv("SB_TRUSTED_LAN","0",1); assert(!peer(10,0,0,146));
    auth_free(); puts("Trusted LAN peer boundaries and ownership passed");
}
