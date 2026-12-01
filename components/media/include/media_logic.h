// SPDX-License-Identifier: MIT
//
// Internet radio (live play-by-play): reading the station directory's answers.
// Pure logic, tested in tests/host/test_media.c.
//   Radio Browser (radio-browser.info), a free community directory of station streams.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "cJSON.h"

typedef enum { MEDIA_CODEC_UNKNOWN, MEDIA_CODEC_MP3, MEDIA_CODEC_AAC, MEDIA_CODEC_HLS, MEDIA_CODEC_OTHER } media_codec_t;

/** What a stream is, from its Content-Type (preferred) or URL. */
media_codec_t media_codec_from(const char *content_type, const char *url);

typedef struct {
    char uuid[40];
    char name[96];
    char country[48];
    char codec[12];
    int bitrate;
    bool playable;          // MP3 or AAC, not HLS, last check OK
} media_station_t;

/** Stations from a Radio Browser /json/stations/search answer, playable ones first.
 *  Returns the count. */
int media_parse_stations(const char *json, media_station_t *out, int max);
/** The stream address of one station from /json/stations/byuuid/<uuid> (url_resolved,
 *  else url). False if missing. */
bool media_station_url(const char *json, char *out, size_t len);
