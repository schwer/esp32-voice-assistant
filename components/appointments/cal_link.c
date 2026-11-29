// SPDX-License-Identifier: MIT
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include "cal_link.h"

/** Value of query parameter `key` in url (raw, still %-encoded), or false. */
static bool query_param(const char *url, const char *key, char *out, size_t len)
{
    const char *q = strchr(url, '?');
    size_t klen = strlen(key);
    for (const char *p = q; p && *p; p = strchr(p, '&')) {
        p++;                                            // past '?' or '&'
        if (!strncmp(p, key, klen) && p[klen] == '=') {
            p += klen + 1;
            size_t n = strcspn(p, "&#");
            if (n >= len) return false;
            memcpy(out, p, n);
            out[n] = 0;
            return n > 0;
        }
    }
    return false;
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    c = (char)tolower((unsigned char)c);
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

static void url_decode(char *s)
{
    char *o = s;
    for (; *s; s++) {
        if (*s == '%' && hexval(s[1]) >= 0 && hexval(s[2]) >= 0) {
            *o++ = (char)(hexval(s[1]) * 16 + hexval(s[2]));
            s += 2;
        } else if (*s == '+') {
            *o++ = ' ';
        } else {
            *o++ = *s;
        }
    }
    *o = 0;
}

/** Standard or URL-safe base64, padding optional. Returns false on bad input. */
static bool b64_decode(const char *in, char *out, size_t len)
{
    unsigned buf = 0, bits = 0;
    size_t o = 0;
    for (; *in && *in != '='; in++) {
        int v;
        char c = *in;
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
        else if (c >= '0' && c <= '9') v = c - '0' + 52;
        else if (c == '+' || c == '-') v = 62;
        else if (c == '/' || c == '_') v = 63;
        else return false;
        buf = (buf << 6) | (unsigned)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (o + 1 >= len) return false;
            out[o++] = (char)((buf >> bits) & 0xFF);
        }
    }
    out[o] = 0;
    return o > 0;
}

/** Percent-encode a calendar id for a URL path (keeps letters, digits, - _ .). */
static bool path_encode(const char *in, char *out, size_t len)
{
    size_t o = 0;
    for (; *in; in++) {
        unsigned char c = (unsigned char)*in;
        if (isalnum(c) || c == '-' || c == '_' || c == '.') {
            if (o + 1 >= len) return false;
            out[o++] = (char)c;
        } else {
            if (o + 3 >= len) return false;
            o += (size_t)snprintf(out + o, len - o, "%%%02X", c);
        }
    }
    out[o] = 0;
    return true;
}

bool cal_link_to_feed(const char *link, char *out, size_t len, bool *google_public)
{
    *google_public = false;
    while (*link == ' ') link++;
    if (!strncmp(link, "webcal://", 9)) {
        int n = snprintf(out, len, "https://%s", link + 9);
        return n > 0 && (size_t)n < len;
    }
    if (strncmp(link, "https://", 8) != 0) return false;
    const char *host = link + 8;
    bool google = !strncmp(host, "calendar.google.com/calendar/", 29);
    char id[300];
    bool have = false;
    if (google && strstr(host, "/ical/") == NULL) {
        char raw[300];
        if (query_param(link, "src", raw, sizeof(raw))) {          // embed?src=
            url_decode(raw);
            snprintf(id, sizeof(id), "%s", raw);
            have = true;
        } else if (query_param(link, "cid", raw, sizeof(raw))) {   // share link ?cid=
            url_decode(raw);
            have = strchr(raw, '@') ? (snprintf(id, sizeof(id), "%s", raw), true)   // sometimes not encoded
                                    : b64_decode(raw, id, sizeof(id));
        }
    }
    if (!have) {
        int n = snprintf(out, len, "%s", link);
        return n > 0 && (size_t)n < len;
    }
    char enc[900];
    if (!path_encode(id, enc, sizeof(enc))) return false;
    int n = snprintf(out, len, "https://calendar.google.com/calendar/ical/%s/public/basic.ics", enc);
    *google_public = true;
    return n > 0 && (size_t)n < len;
}
