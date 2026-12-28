// A check by hand, not one of the automatic tests: evo-07-kitchen's h2core.c
// against a real server. TLS is done by an `openssl s_client` at the other
// end of two pipes. It does NOT check the server's certificate: never send a
// real token with it.
//   cc -std=gnu17 -Wall -Wextra -Werror tests/host/h2_live.c
//      cores3-lite/evo-07-kitchen/main/h2core.c -o .tools/h2_live
//   .tools/h2_live [-n times] [-w seconds between] [-c cap] [-H name value]
//      [-d file] host[:port] path file
// The answer's body goes to `file`. With -d, a POST of that file's bytes.
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <time.h>
#include <unistd.h>
#include "../../cores3-lite/evo-07-kitchen/main/h2core.h"

typedef struct {
    int in, out;
} pipes_t;

static int p_read(void *io, uint8_t *buf, int max, int timeout_ms)
{
    const int fd = ((pipes_t *)io)->in;
    fd_set set;
    FD_ZERO(&set);
    FD_SET(fd, &set);
    struct timeval tv = {.tv_sec = timeout_ms / 1000, .tv_usec = (timeout_ms % 1000) * 1000};
    const int r = select(fd + 1, &set, NULL, NULL, &tv);
    if (r <= 0) {
        return r;
    }
    const ssize_t n = read(fd, buf, (size_t)max);
    return n > 0 ? (int)n : -1;
}

static int p_write(void *io, const uint8_t *buf, int n)
{
    while (n > 0) {
        const ssize_t w = write(((pipes_t *)io)->out, buf, (size_t)n);
        if (w <= 0) {
            return -1;
        }
        buf += w;
        n -= (int)w;
    }
    return 0;
}

static int64_t p_now(void *io)
{
    (void)io;
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static int usage(void)
{
    fprintf(stderr, "h2_live [-n times] [-w seconds] [-c cap] [-H name value] "
                    "[-d file] host[:port] path file\n");
    return 2;
}

int main(int argc, char **argv)
{
    int times = 1, wait_s = 0, cap = 4 << 20, i = 1;
    const char *header = NULL, *value = NULL, *data = NULL;
    for (; i + 1 < argc && argv[i][0] == '-'; i += 2) {
        if (!strcmp(argv[i], "-n")) {
            times = atoi(argv[i + 1]);
        } else if (!strcmp(argv[i], "-w")) {
            wait_s = atoi(argv[i + 1]);
        } else if (!strcmp(argv[i], "-c")) {
            cap = atoi(argv[i + 1]);
        } else if (!strcmp(argv[i], "-d")) {
            data = argv[i + 1];
        } else if (!strcmp(argv[i], "-H") && i + 2 < argc) {
            header = argv[i + 1];
            value = argv[i + 2];
            i++;
        } else {
            return usage();
        }
    }
    if (argc - i != 3 || cap < 0) {
        return usage();
    }
    static uint8_t body[H2CORE_BODY_MAX + 1];
    int body_len = 0;
    if (data) {
        FILE *d = fopen(data, "rb");
        if (!d) {
            perror(data);
            return 1;
        }
        body_len = (int)fread(body, 1, sizeof(body), d);
        fclose(d);
    }
    char host[64], where[80];
    snprintf(where, sizeof(where), "%s%s", argv[i], strchr(argv[i], ':') ? "" : ":443");
    snprintf(host, sizeof(host), "%s", argv[i]);
    host[strcspn(host, ":")] = 0;

    int to[2], from[2];
    if (pipe(to) || pipe(from)) {
        return 1;
    }
    signal(SIGPIPE, SIG_IGN);
    const pid_t child = fork();
    if (child < 0) {
        return 1;
    }
    if (child == 0) {
        dup2(to[0], 0);
        dup2(from[1], 1);
        close(to[0]);
        close(to[1]);
        close(from[0]);
        close(from[1]);
        if (!freopen("/dev/null", "w", stderr)) {
            _exit(127);
        }
        execlp("openssl", "openssl", "s_client", "-quiet", "-alpn", "h2", "-servername", host,
               "-connect", where, (char *)NULL);
        _exit(127);
    }
    close(to[0]);
    close(from[1]);
    pipes_t pipes = {from[0], to[1]};
    const h2_io_t io = {p_read, p_write, p_now, &pipes};
    static h2core_t c;
    char *out = malloc((size_t)cap + 1);
    int status = -1, len = 0;
    if (out && h2core_start(&c, &io, host)) {
        for (int k = 0; k < times; k++) {
            if (k) {
                sleep((unsigned)wait_s);
            }
            const int64_t t0 = p_now(NULL);
            status = data ? h2core_post(&c, argv[i + 1], header, value, "application/octet-stream",
                                        body, body_len, out, cap, 15000, &len)
                          : h2core_get(&c, argv[i + 1], header, value, out, cap, 15000, &len);
            printf("%s%s: status %d, %d bytes, %d ms%s%s\n", argv[i], argv[i + 1], status, len,
                   (int)(p_now(NULL) - t0), c.goaway ? ", GOAWAY" : "", c.dead ? ", dead" : "");
        }
    }
    FILE *o = fopen(argv[i + 2], "wb");
    if (o) {
        fwrite(out, 1, (size_t)len, o);
        fclose(o);
    }
    kill(child, SIGTERM);
    free(out);
    return status > 0 ? 0 : 1;
}
