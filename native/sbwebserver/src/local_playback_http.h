#ifndef SB_LOCAL_PLAYBACK_HTTP_H
#define SB_LOCAL_PLAYBACK_HTTP_H
#include "mongoose.h"
int local_playback_http_init(void);
void local_playback_http_free(void);
void local_playback_http_tick(void);
int local_playback_http_headers(struct mg_connection *, struct mg_http_message *);
int local_playback_http_handle(struct mg_connection *, struct mg_http_message *, int readonly);
#endif
