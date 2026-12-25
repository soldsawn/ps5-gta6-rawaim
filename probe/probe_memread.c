/* Read-only memory reader for GTA VI (PPSA38500), used from a PC while looking for flags.
 * Never writes to the game and installs no hook. Accepts one TCP client on port 9099 and
 * exits when it disconnects, after 5 idle minutes, or if nobody connects within 60 s.
 * Request: u64 address, u32 length (max 1 MB). Reply: i32 status (0 = ok), then the data.
 * Address 0 returns the eboot base (u64). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/user.h>
#include <netinet/in.h>
#include <unistd.h>
#include <ps5/kernel.h>

#define TITLE "PPSA38500"
#define PORT  9099
#define MAXRD (1u << 20)

int sceKernelGetAppInfo(pid_t pid, void *info);

static int title_of(pid_t pid, char out[16]) {
    uint8_t info[0x100];
    size_t i, k;
    memset(info, 0, sizeof info);
    if (sceKernelGetAppInfo(pid, info)) return -1;
    for (i = 0; i + 9 <= sizeof info; i++) {
        for (k = 0; k < 9; k++) {
            uint8_t c = info[i + k];
            if (k < 4 ? (c < 'A' || c > 'Z') : (c < '0' || c > '9')) break;
        }
        if (k == 9) { memcpy(out, info + i, 9); out[9] = 0; return 0; }
    }
    return -1;
}

static pid_t find_gta(void) {
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
    size_t sz = 0;
    uint8_t *buf, *p;
    pid_t found = -1;
    char tid[16];
    if (sysctl(mib, 4, NULL, &sz, NULL, 0) || !(buf = malloc(sz))) return -1;
    if (sysctl(mib, 4, buf, &sz, NULL, 0)) { free(buf); return -1; }
    for (p = buf; p < buf + sz;) {
        struct kinfo_proc *ki = (struct kinfo_proc *)p;
        if (ki->ki_structsize <= 0) break;
        p += ki->ki_structsize;
        if (ki->ki_pid <= 0 || strncmp(ki->ki_comm, "eboot.bin", 9)) continue;
        if (!title_of(ki->ki_pid, tid) && !strcmp(tid, TITLE)) { found = ki->ki_pid; break; }
    }
    free(buf);
    return found;
}

static uint64_t eboot_base(pid_t pid) {
    uint32_t h;
    if (kernel_dynlib_handle(pid, "eboot.bin", &h)) return 0;
    intptr_t b = kernel_dynlib_mapbase_addr(pid, h);
    return b > 0 ? (uint64_t)b : 0;
}

static uint64_t g_dmap, g_cr3;
static uint64_t proc_cr3(pid_t pid) {
    intptr_t proc = kernel_get_proc(pid);
    if (!proc || !KERNEL_OFFSET_VMSPACE_VM_PMAP) return 0;
    uint64_t vms = (uint64_t)kernel_getlong(proc + KERNEL_OFFSET_PROC_P_VMSPACE);
    uint64_t d[2];
    if (!vms || kernel_copyout((intptr_t)(vms + KERNEL_OFFSET_VMSPACE_VM_PMAP + 32), d, sizeof d)) return 0;
    g_dmap = d[0] - d[1];
    return d[1];
}

static uint64_t v2p(uint64_t va, uint64_t *lim) {
    uint64_t e = g_cr3 & 0x000ffffffffff000ull;
    for (int sh = 39; sh >= 12; sh -= 9) {
        e = (uint64_t)kernel_getlong((intptr_t)(g_dmap + e + ((va >> sh) & 0x1ff) * 8));
        if (!(e & 1)) return (uint64_t)-1;
        if ((e & 0x80) || sh == 12) {
            e &= (1ull << 52) - (1ull << sh);
            e |= va & ((1ull << sh) - 1);
            if (lim) *lim = (e | ((1ull << sh) - 1)) + 1;
            return e;
        }
        e &= 0x000ffffffffff000ull;
    }
    return (uint64_t)-1;
}

static int phys_rd(uint64_t va, void *buf, size_t len) {
    uint8_t *p = buf;
    while (len) {
        uint64_t lim = 0, pa = v2p(va, &lim);
        if (pa == (uint64_t)-1) return -1;
        size_t c = (size_t)(lim - pa);
        if (c > len) c = len;
        int r = kernel_copyout((intptr_t)(g_dmap + pa), p, c);
        if (r) return -1;
        va += c;
        p += c;
        len -= c;
    }
    return 0;
}

static int xfer(int fd, void *buf, size_t n, int out) {
    uint8_t *p = buf;
    while (n) {
        ssize_t r = out ? send(fd, p, n, 0) : recv(fd, p, n, 0);
        if (r <= 0) return -1;
        p += r;
        n -= (size_t)r;
    }
    return 0;
}

int main(void) {
    static uint8_t buf[MAXRD];
    pid_t pid = find_gta();
    uint64_t base = pid > 0 ? eboot_base(pid) : 0;
    g_cr3 = base ? proc_cr3(pid) : 0;
    if (!g_cr3) { printf("memread: %s not found\n", TITLE); return 1; }

    int s = socket(AF_INET, SOCK_STREAM, 0), one = 1;
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons(PORT);
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (bind(s, (struct sockaddr *)&a, sizeof a) || listen(s, 1)) { printf("memread: bind failed\n"); return 1; }
    printf("memread: pid=%d base=0x%llx port=%d\n", (int)pid, (unsigned long long)base, PORT);
    fflush(stdout);

    fd_set r;
    struct timeval tv = { 60, 0 };
    FD_ZERO(&r);
    FD_SET(s, &r);
    if (select(s + 1, &r, NULL, NULL, &tv) <= 0) return 0;
    int c = accept(s, NULL, NULL);
    close(s);
    if (c < 0) return 1;
    struct timeval idle = { 300, 0 };
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &idle, sizeof idle);

    struct __attribute__((packed)) { uint64_t va; uint32_t len; } q;
    while (!xfer(c, &q, sizeof q, 0)) {
        int32_t st = 0;
        if (q.va == 0) { q.len = 8; memcpy(buf, &base, 8); }
        else if (q.len > MAXRD || q.va < 0x400000ull || q.va >= (1ull << 47) || find_gta() != pid) st = -1;
        else st = phys_rd(q.va, buf, q.len);
        if (xfer(c, &st, 4, 1) || (st == 0 && xfer(c, buf, q.len, 1))) break;
    }
    close(c);
    return 0;
}
