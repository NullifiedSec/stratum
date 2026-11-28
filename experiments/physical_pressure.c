#define _GNU_SOURCE
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <time.h>
#include <unistd.h>

enum { BLOCK = 262144, IO = 4096, BLOCKS = 1024, WORKERS = 8, OPS = 2048 };
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static unsigned char value(unsigned b, unsigned j) { return (unsigned char)(b * 31u + (b >> 8) * 17u + j * 7u); }
static uint32_t rng(uint32_t *s) { uint32_t x = *s; x ^= x << 13; x ^= x >> 17; x ^= x << 5; return *s = x; }
static int changed(unsigned b) { return b % 8 == 0; }
static int check(const unsigned char *buf, unsigned b, unsigned len, int updated) {
    for (unsigned j = 0; j < len; ++j)
        if (buf[j] != (updated && changed(b) && j < IO ? 0xa5 : value(b, j))) {
            fprintf(stderr, "mismatch block=%u byte=%u\n", b, j);
            return 1;
        }
    return 0;
}
struct worker { int fd, fail; unsigned id, phase; double *lat; };
static void *run(void *ptr) {
    struct worker *w = ptr;
    unsigned char *buf;
    if (posix_memalign((void **)&buf, IO, IO)) { w->fail = 1; return NULL; }
    uint32_t s = 0x9e3779b9u ^ (w->id + 1u) * 0x85ebca6bu;
    for (unsigned i = 0; i < OPS / WORKERS; ++i) {
        unsigned p = rng(&s) % 100, r = rng(&s);
        unsigned b = p < 70 ? w->phase * 128 + r % 64 : r % BLOCKS;
        double t = now();
        ssize_t n = pread(w->fd, buf, IO, (off_t)b * BLOCK);
        w->lat[i] = (now() - t) * 1000;
        if (n != IO || check(buf, b, IO, 0)) { w->fail = 1; break; }
    }
    free(buf);
    return NULL;
}
static int cmp(const void *a, const void *b) { double x = *(const double*)a, y = *(const double*)b; return (x > y) - (x < y); }
int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "guest-bootstrap")) {
        if (mount("proc", "/proc", "proc", 0, NULL) || mount("sysfs", "/sys", "sysfs", 0, NULL) ||
            mount("devtmpfs", "/dev", "devtmpfs", 0, NULL)) { perror("bootstrap"); return 1; }
        return 0;
    }
    if (argc != 3) return 2;
    int seed = !strcmp(argv[1], "seed"), write = !strcmp(argv[1], "write"), verify = !strcmp(argv[1], "verify");
    int phase = argv[1][0] - 'A';
    if (!seed && !write && !verify && (strlen(argv[1]) != 1 || phase < 0 || phase > 3)) return 2;
    int fd = open(argv[2], (seed || write ? O_RDWR : O_RDONLY) | O_DIRECT);
    if (fd < 0) { perror("open"); return 1; }
    double t = now();
    if (seed || write || verify) {
        unsigned char *buf;
        if (posix_memalign((void **)&buf, IO, BLOCK)) return 1;
        for (unsigned b = 0; b < BLOCKS; ++b) {
            if (write && !changed(b)) continue;
            unsigned len = write ? IO : BLOCK;
            if (seed || write) {
                for (unsigned j = 0; j < len; ++j) buf[j] = write ? 0xa5 : value(b,j);
                if (pwrite(fd, buf, len, (off_t)b * BLOCK) != len) { perror("write"); return 1; }
            } else if (pread(fd, buf, len, (off_t)b * BLOCK) != len || check(buf,b,len,1)) return 1;
        }
        if ((seed || write) && fsync(fd)) { perror("fsync"); return 1; }
        free(buf);
        printf("RESULT %s %s seconds=%.6f verified=yes\n", argv[1], argv[2], now()-t);
    } else {
        double lat[OPS];
        pthread_t threads[WORKERS];
        struct worker w[WORKERS];
        for (unsigned i = 0; i < WORKERS; ++i) {
            w[i] = (struct worker){fd,0,i,(unsigned)phase,lat+i*(OPS/WORKERS)};
            if (pthread_create(&threads[i],NULL,run,&w[i])) return 1;
        }
        int failure=0;
        for (unsigned i=0;i<WORKERS;++i) { pthread_join(threads[i],NULL); failure |= w[i].fail; }
        if (failure) return 1;
        double elapsed=now()-t;
        qsort(lat,OPS,sizeof(*lat),cmp);
        printf("RESULT %s %s ops=%u seconds=%.6f p50_ms=%.4f p95_ms=%.4f p99_ms=%.4f verified=yes\n",
               argv[1],argv[2],OPS,elapsed,lat[(OPS-1)*50/100],lat[(OPS-1)*95/100],lat[(OPS-1)*99/100]);
    }
    close(fd);
    return 0;
}
