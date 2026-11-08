#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
static char records[16384];
static void capture_log(const char *format,...) {
    size_t n=strlen(records);va_list args;
    va_start(args,format);vsnprintf(records+n,sizeof records-n,format,args);va_end(args);
}
#define SB_SERVICE_LOG_ENABLED 1
#define sb_service_log capture_log
int sb_service_syslog_enabled = 1;
#include "../../native/common/http_trace.h"
int main(void) {
    sb_http_trace trace,second;
    unsetenv("SB_HTTP_TRACE");
    sb_trace_begin(&trace,"test","GET","https://example.com/",NULL);
    assert(!records[0]);
    setenv("SB_HTTP_TRACE","1",1);
    sb_trace_begin(&trace,"test","GET","https://user:SECRET@example.com/logo?token=TOKEN","jive-1");
    sb_trace_header(&trace,302,"",0);
    const char location[]="Location: https://example.com/new?secret=TOKEN\r\n";
    sb_trace_header(&trace,0,location,sizeof location-1);
    sb_trace_end(&trace,302,123,"cancelled\nunsafe");
    sb_trace_begin(&second,"test","GET","https://example.com/logo",NULL);
    assert(strcmp(trace.id,second.id));
    assert(!strstr(records,"SECRET") && !strstr(records,"TOKEN"));
    assert(strstr(records,"event=response") && strstr(records,"status=302"));
    assert(strstr(records,"bytes=123") && strstr(records,"cancelled_unsafe"));
    char parent[80];sb_trace_parent("GET / HTTP/1.1\r\nx-sb-trace-id: jive-123-7\r\n\r\n",parent,sizeof parent);
    assert(!strcmp(parent,"jive-123-7"));
    records[0]=0;
    sb_service_syslog_enabled=0;
    sb_trace_log("must not fall back to stderr or syslog");
    assert(!records[0]);
    puts("Native HTTP trace metadata, IDs, redaction and parent header tests passed");
    return 0;
}
