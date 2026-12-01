// SPDX-License-Identifier: MIT
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "media_logic.h"

static void copy(char *dst, size_t len, const char *src) { snprintf(dst, len, "%s", src ? src : ""); }

static bool ends_with(const char *s, const char *tail)
{
    size_t a = strlen(s), b = strlen(tail);
    return a >= b && !strcasecmp(s + a - b, tail);
}

media_codec_t media_codec_from(const char *ct, const char *url)
{
    if (ct && *ct) {
        if (strstr(ct, "mpegurl") || strstr(ct, "MPEGURL")) return MEDIA_CODEC_HLS;
        if (!strncasecmp(ct, "audio/mpeg", 10) || !strncasecmp(ct, "audio/mp3", 9)) return MEDIA_CODEC_MP3;
        if (!strncasecmp(ct, "audio/aac", 9) || !strncasecmp(ct, "audio/aacp", 10) ||
            !strncasecmp(ct, "audio/x-aac", 11)) return MEDIA_CODEC_AAC;
        if (!strncasecmp(ct, "audio/", 6) || !strncasecmp(ct, "application/ogg", 15)) return MEDIA_CODEC_OTHER;
    }
    if (!url) return MEDIA_CODEC_UNKNOWN;
    char path[300];
    copy(path, sizeof(path), url);
    path[strcspn(path, "?#")] = 0;
    if (ends_with(path, ".m3u8")) return MEDIA_CODEC_HLS;
    if (ends_with(path, ".mp3")) return MEDIA_CODEC_MP3;
    if (ends_with(path, ".aac") || ends_with(path, ".aacp")) return MEDIA_CODEC_AAC;
    if (ends_with(path, ".m4a") || ends_with(path, ".ogg") || ends_with(path, ".opus")) return MEDIA_CODEC_OTHER;
    return MEDIA_CODEC_UNKNOWN;
}

static int num(const cJSON *o, const char *k)
{
    const cJSON *v = cJSON_GetObjectItem(o, k);
    if (cJSON_IsNumber(v)) return v->valueint;
    if (cJSON_IsString(v)) return atoi(v->valuestring);
    if (cJSON_IsBool(v)) return cJSON_IsTrue(v);
    return 0;
}

int media_parse_stations(const char *json, media_station_t *out, int max)
{
    cJSON *arr = cJSON_Parse(json);
    int n = 0;
    for (int pass = 0; pass < 2; pass++) {             // playable ones first
        const cJSON *s;
        cJSON_ArrayForEach(s, arr) {
            if (n >= max) break;
            const char *codec = cJSON_GetStringValue(cJSON_GetObjectItem(s, "codec"));
            bool hls = num(s, "hls") != 0;
            bool ok = !cJSON_GetObjectItem(s, "lastcheckok") || num(s, "lastcheckok") == 1;
            bool known = codec && (!strcasecmp(codec, "MP3") || !strcasecmp(codec, "AAC") || !strcasecmp(codec, "AAC+"));
            bool playable = known && !hls && ok;
            if (playable != (pass == 0)) continue;
            const char *uuid = cJSON_GetStringValue(cJSON_GetObjectItem(s, "stationuuid"));
            if (!uuid || !uuid[0]) continue;
            media_station_t *m = &out[n++];
            copy(m->uuid, sizeof(m->uuid), uuid);
            copy(m->name, sizeof(m->name), cJSON_GetStringValue(cJSON_GetObjectItem(s, "name")));
            copy(m->country, sizeof(m->country), cJSON_GetStringValue(cJSON_GetObjectItem(s, "country")));
            copy(m->codec, sizeof(m->codec), codec);
            m->bitrate = num(s, "bitrate");
            m->playable = playable;
        }
    }
    cJSON_Delete(arr);
    return n;
}

bool media_station_url(const char *json, char *out, size_t len)
{
    cJSON *arr = cJSON_Parse(json);
    const cJSON *s = cJSON_IsArray(arr) ? cJSON_GetArrayItem(arr, 0) : arr;
    const char *u = cJSON_GetStringValue(cJSON_GetObjectItem(s, "url_resolved"));
    if (!u || !u[0]) u = cJSON_GetStringValue(cJSON_GetObjectItem(s, "url"));
    bool ok = u && u[0] && strlen(u) < len && (!strncmp(u, "http://", 7) || !strncmp(u, "https://", 8));
    if (ok) copy(out, len, u);
    cJSON_Delete(arr);
    return ok;
}
