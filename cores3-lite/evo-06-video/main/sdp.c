#include "sdp.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#ifndef ESP_PLATFORM
#include <arpa/inet.h>
#endif

int sdp_answer(char *sdp, sdp_answer_t *a, char *why, int ws)
{
    memset(a, 0, sizeof *a);
    int setup_ok = 1, have_fp = 0;
    for (char *l = strtok(sdp, "\r\n"); l; l = strtok(NULL, "\r\n")) {
        if (!strncmp(l, "m=audio ", 8) && !a->audio[0])
            strlcpy(a->audio, l + 8, sizeof a->audio);
        else if (!strncmp(l, "a=ice-ufrag:", 12) && !a->ufrag[0])
            strlcpy(a->ufrag, l + 12, sizeof a->ufrag);
        else if (!strncmp(l, "a=ice-pwd:", 10) && !a->pwd[0])
            strlcpy(a->pwd, l + 10, sizeof a->pwd);
        else if (!strncasecmp(l, "a=fingerprint:sha-256 ", 22) && !have_fp) {
            const char *p = l + 22; // exactly 32 hex pairs separated by ':'
            if (strlen(p) != 95)
                return snprintf(why, ws, "fingerprint"), -1;
            for (int i = 0; i < 32; i++, p += 3) {
                if (!isxdigit((unsigned char)p[0]) || !isxdigit((unsigned char)p[1]) ||
                    (i < 31 && p[2] != ':'))
                    return snprintf(why, ws, "fingerprint"), -1;
                sscanf(p, "%2hhx", &a->fp[i]);
            }
            have_fp = 1;
        } else if (!strncmp(l, "a=setup:", 8))
            setup_ok &= !strcmp(l + 8, "passive");
        else if (!strncmp(l, "a=candidate:", 12) && a->ncand < SDP_MAX_CAND) {
            char proto[8], ip[48], typ[16];
            int comp, port;
            unsigned long prio;
            struct sockaddr_in *c = &a->cand[a->ncand];
            if (sscanf(l + 12, "%*s %d %7s %lu %47s %d typ %15s", &comp, proto, &prio, ip, &port,
                       typ) == 6 &&
                comp == 1 && !strcasecmp(proto, "udp") && port > 0 && port < 65536 &&
                inet_pton(AF_INET, ip, &c->sin_addr) == 1) {
                c->sin_family = AF_INET;
                c->sin_port = htons(port);
                a->ncand++;
            }
        }
    }
    if (!a->ufrag[0] || !a->pwd[0] || !have_fp)
        return snprintf(why, ws, "no ice or fingerprint"), -1;
    if (!setup_ok)
        return snprintf(why, ws, "setup not passive"), -1;
    if (!a->ncand)
        return snprintf(why, ws, "no IPv4 UDP candidate"), -1;
    return 0;
}
