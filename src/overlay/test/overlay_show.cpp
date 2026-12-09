// Show norns frames (PGM, levels 0-15) through overlay::Display from outside MPC: borrows MPC's display descriptor
// (pidfd_getfd) so the module finds it in /proc/self/fd exactly as it does inside the plugin.
//   overlay_show <seconds per frame> frame1.pgm [frame2.pgm ...]
#include "overlay.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <string>
#include <sys/syscall.h>
#include <unistd.h>
#include <vector>
static int mpcPid() {
    DIR *d = opendir("/proc"); int found = -1;
    while (dirent *e = readdir(d)) { int pid = atoi(e->d_name); if (pid <= 0) continue; char p[64], x[256] = {0};
        snprintf(p, sizeof p, "/proc/%d/exe", pid); if (readlink(p, x, sizeof x - 1) > 0 && !strcmp(x, "/usr/bin/MPC")) { found = pid; break; } }
    closedir(d); return found;
}
static int cardFd(int pid) {
    char dir[64]; snprintf(dir, sizeof dir, "/proc/%d/fd", pid); DIR *d = opendir(dir); int found = -1;
    while (dirent *e = readdir(d)) { char p[128], t[256] = {0}; snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        if (readlink(p, t, sizeof t - 1) > 0 && !strcmp(t, "/dev/dri/card1")) { found = atoi(e->d_name); break; } }
    closedir(d); return found;
}
int main(int argc, char **argv) {
    if (argc < 3) return 2;
    const int pid = mpcPid(), tfd = pid > 0 ? cardFd(pid) : -1;
    const int pidfd = (int)syscall(434, pid, 0), fd = (int)syscall(438, pidfd, tfd, 0);
    printf("borrowed MPC fd %d as %d\n", tfd, fd);
    if (fd < 0) return 1;
    overlay::Display disp;
    if (!disp.start()) { printf("start: %s\n", disp.error().c_str()); return 1; }
    printf("overlay started\n"); fflush(stdout);
    for (int i = 2; i < argc; i++) {
        FILE *f = fopen(argv[i], "rb"); if (!f) continue;
        std::vector<uint8_t> d(9000); size_t n = fread(d.data(), 1, d.size(), f); fclose(f);
        size_t hdr = 0; for (int nl = 0; hdr < n && nl < 3; hdr++) if (d[hdr] == '\n') nl++;
        if (n - hdr < 8192) continue;
        disp.show(d.data() + hdr);
        printf("showing %s\n", argv[i]); fflush(stdout);
        usleep((useconds_t)(atof(argv[1]) * 1e6));
    }
    disp.stop();
    printf("stopped\n");
    close(fd); close(pidfd);
}
