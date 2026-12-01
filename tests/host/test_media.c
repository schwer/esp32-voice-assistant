// SPDX-License-Identifier: MIT
// Internet radio (play-by-play) (components/media/media_logic.c).
#include <stdlib.h>
#include <string.h>
#include "test.h"
#include "media_logic.h"

static void tells_streams_apart(void)
{
    CHECK(media_codec_from("audio/mpeg", NULL) == MEDIA_CODEC_MP3);
    CHECK(media_codec_from("audio/aacp", "x") == MEDIA_CODEC_AAC);
    CHECK(media_codec_from("audio/aac; charset=x", NULL) == MEDIA_CODEC_AAC);
    CHECK(media_codec_from("application/vnd.apple.mpegurl", NULL) == MEDIA_CODEC_HLS);
    CHECK(media_codec_from("audio/ogg", NULL) == MEDIA_CODEC_OTHER);
    CHECK(media_codec_from(NULL, "https://x.example/live.m3u8?token=1") == MEDIA_CODEC_HLS);
    CHECK(media_codec_from("", "https://cdn.example/live.MP3?ref=x") == MEDIA_CODEC_MP3);
    CHECK(media_codec_from("", "https://cdn.example/live.m4a") == MEDIA_CODEC_OTHER);
    CHECK(media_codec_from("application/octet-stream", "https://s.example/stream") == MEDIA_CODEC_UNKNOWN);
}

static void reads_radio_browser_results(void)
{
    static const char json[] =
        "[{\"stationuuid\":\"aaa\",\"name\":\"Sports Talk HLS\",\"codec\":\"AAC\",\"bitrate\":64,\"hls\":1,\"lastcheckok\":1,\"country\":\"US\"},"
        " {\"stationuuid\":\"bbb\",\"name\":\"WXYZ 660 Sports\",\"codec\":\"MP3\",\"bitrate\":128,\"hls\":0,\"lastcheckok\":1,\"country\":\"The United States Of America\"},"
        " {\"stationuuid\":\"ccc\",\"name\":\"Broken\",\"codec\":\"MP3\",\"hls\":0,\"lastcheckok\":0},"
        " {\"stationuuid\":\"ddd\",\"name\":\"College Radio\",\"codec\":\"AAC+\",\"bitrate\":48,\"hls\":0,\"lastcheckok\":1},"
        " {\"name\":\"no uuid\",\"codec\":\"MP3\"}]";
    media_station_t st[8];
    int n = media_parse_stations(json, st, 8);
    CHECK(n == 4);
    CHECK(!strcmp(st[0].uuid, "bbb") && st[0].playable && st[0].bitrate == 128);
    CHECK(!strcmp(st[1].uuid, "ddd") && st[1].playable);
    CHECK(!st[2].playable && !st[3].playable);           // HLS and broken last
    CHECK(media_parse_stations("not json", st, 8) == 0);
    char url[200];
    CHECK(media_station_url("[{\"url\":\"http://a/x.pls\",\"url_resolved\":\"https://s.example/live.mp3\"}]", url, sizeof(url)));
    CHECK(!strcmp(url, "https://s.example/live.mp3"));
    CHECK(media_station_url("[{\"url\":\"http://s.example:8000/stream\",\"url_resolved\":\"\"}]", url, sizeof(url)));
    CHECK(!strcmp(url, "http://s.example:8000/stream"));
    CHECK(!media_station_url("[{\"url\":\"file:///etc/passwd\"}]", url, sizeof(url)));
    CHECK(!media_station_url("[]", url, sizeof(url)));
}

int main(void)
{
    RUN(tells_streams_apart);
    RUN(reads_radio_browser_results);
    TEST_MAIN_END("media");
}
