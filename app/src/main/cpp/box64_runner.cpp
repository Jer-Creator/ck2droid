/**
 * box64_runner.cpp — menjalankan binary `ck2` (Linux ELF x86_64) via Box64 di Android ARM64.
 *
 * Strategi:
 *  1. fork() → child
 *  2. child: setup env (LD_LIBRARY_PATH, BOX64_*, SDL/GL), chdir ke working dir,
 *     exec box64 <ck2> <args>
 *  3. parent: kembalikan PID
 *
 * Box64 binary + libs disimpan di filesDir/box64/ (diekstrak dari assets saat instalasi).
 */
#include <jni.h>
#include <android/log.h>
#include <string>
#include <vector>
#include <map>
#include <sstream>
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <cerrno>
#include <unistd.h>
#include <poll.h>
#include <ctime>
#include <utility>
#include <sys/wait.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <signal.h>
#include <fcntl.h>
#include <dirent.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>


// Diagnostik M3.3c: uji koneksi native (arm64/app) ke X server mini 127.0.0.1:6000.
// Memisahkan masalah "socket diblokir Android" dari "guest x86_64 gagal connect".
static std::string xs_probe() {
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return std::string("[xprobe] socket gagal: ") + strerror(errno);
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons(6000);
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    int r = connect(s, (struct sockaddr*)&a, sizeof(a));
    if (r != 0) { int e = errno; close(s); return std::string("[xprobe] connect gagal: ") + strerror(e); }
    struct timeval tv; tv.tv_sec = 1; tv.tv_usec = 0;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    unsigned char b[8] = {0};
    ssize_t n = read(s, b, 8);   // server menunggu setup request dulu → timeout (-1) itu normal
    close(s);
    char buf[160];
    snprintf(buf, sizeof(buf), "[xprobe] connect OK (baca=%zd%s)", n, n > 0 ? " byte" : " timeout normal");
    return std::string(buf);
}

// ─── M3.3: X server mini in-process (xserver.c) ───
extern "C" int xs_start(int width, int height);
extern "C" void xs_stop(void);
extern "C" int xs_stats(char* out, int n);

// Telemetri: baca /proc/<pid>/stat → state, utime+stime (dtk CPU), jumlah thread.
static void ck2_proc_stat(pid_t pid, char* state, double* cpu_sec, int* threads)
{
    *state = '?'; *cpu_sec = -1; *threads = -1;
    char path[64];
    snprintf(path, sizeof(path), "/proc/%d/stat", (int)pid);
    FILE* f = fopen(path, "r");
    if (!f) return;
    char line[1024];
    size_t n = fread(line, 1, sizeof(line) - 1, f);
    fclose(f);
    line[n] = 0;
    char* p = strrchr(line, ')');
    if (!p || p[1] != ' ' || p[2] == 0) return;
    *state = p[2];
    // token setelah ") ": 0=state 1=ppid ... 11=utime 12=stime ... 17=num_threads
    int idx = 0;
    char* save = nullptr;
    for (char* t = strtok_r(p + 2, " ", &save); t; t = strtok_r(nullptr, " ", &save), idx++) {
        if (idx == 11) { /* utime */ 
            long long v = atoll(t);
            *cpu_sec = (double)v / 100.0;   // USER_HZ = 100
        } else if (idx == 12) {
            long long v = atoll(t);
            if (*cpu_sec >= 0) *cpu_sec += (double)v / 100.0;
        } else if (idx == 17) {
            *threads = atoi(t);
            break;
        }
    }
}

// Ringkasan thread: total CPU proses, jumlah thread, thread terberat (paling banyak CPU).
static int ck2_thread_summary(pid_t pid, double* cpu_total, int* nthreads, int* nrun, char* heaviest_state)
{
    *cpu_total = 0; *nthreads = 0; *nrun = 0; *heaviest_state = '?';
    char dir[64];
    snprintf(dir, sizeof(dir), "/proc/%d/task", (int)pid);
    DIR* d = opendir(dir);
    if (!d) return -1;
    int best_tid = -1; double best_cpu = -1;
    struct dirent* e;
    while ((e = readdir(d)) != nullptr) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
        int tid = atoi(e->d_name);
        char st = '?'; double cpu = -1; int thr = -1;
        ck2_proc_stat((pid_t)tid, &st, &cpu, &thr);
        if (cpu < 0) continue;
        (*nthreads)++;
        *cpu_total += cpu;
        if (st == 'R') (*nrun)++;
        // utamakan thread bersatus R (sedang jalan) dengan CPU terbesar
        bool better = false;
        if (best_tid < 0) better = true;
        else if (st == 'R' && *heaviest_state != 'R') better = true;
        else if (st == 'R' && *heaviest_state == 'R' && cpu > best_cpu) better = true;
        else if (st != 'R' && *heaviest_state != 'R' && cpu > best_cpu) better = true;
        if (better) { best_cpu = cpu; best_tid = tid; *heaviest_state = st; }
    }
    closedir(d);
    return best_tid;
}

#define TAG "CK2Droid-Box64"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO,  TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, TAG, __VA_ARGS__)

namespace box64 {

static std::string g_box64_bin;      // path ke binary box64
static int         g_pid = -1;
static std::string ensure_executable(const std::string& exe_path, const std::string& home_dir);

// ─── JSON parser minimal (untuk env vars) ───
static std::map<std::string, std::string> parse_flat_json(const std::string& j) {
    std::map<std::string, std::string> out;
    size_t i = 0;
    while ((i = j.find('"', i)) != std::string::npos) {
        size_t ks = i + 1;
        size_t ke = j.find('"', ks);
        if (ke == std::string::npos) break;
        std::string key = j.substr(ks, ke - ks);
        size_t colon = j.find(':', ke);
        if (colon == std::string::npos) break;
        size_t vs = j.find('"', colon);
        if (vs == std::string::npos) break;
        size_t ve = j.find('"', vs + 1);
        if (ve == std::string::npos) break;
        out[key] = j.substr(vs + 1, ve - vs - 1);
        i = ve + 1;
    }
    return out;
}

bool set_env_from_json(const std::string& json) {
    auto map = parse_flat_json(json);
    for (auto& [k, v] : map) {
        LOGI("  env %s=%s", k.c_str(), v.c_str());
        setenv(k.c_str(), v.c_str(), 1);
    }
    return true;
}

bool self_test() {
    // Cek box64 binary ada & executable
    if (g_box64_bin.empty()) return false;
    return access(g_box64_bin.c_str(), X_OK) == 0;
}

std::string version() {
    // Jalankan `box64 -v` singkat
    if (g_box64_bin.empty()) return "box64 (belum diekstrak)";
    FILE* p = popen((g_box64_bin + " --version 2>&1 | head -1").c_str(), "r");
    if (!p) return "unknown";
    char buf[256] = {0};
    if (fgets(buf, sizeof(buf), p)) {}
    pclose(p);
    std::string s(buf);
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    return s.empty() ? "box64" : s;
}

void set_box64_binary(const std::string& path) { g_box64_bin = path; }

static std::string native_gl_dir(const std::string& home_dir);

int launch(const std::string& exe, const std::string& workdir,
           int renderer, const std::string& res, bool fullscreen,
           const std::string& extra_args, const std::string& env_json) {

    // Resolusi env dari JSON
    set_env_from_json(env_json);

    // /storage (FUSE) tidak mengizinkan exec → salin binary ke filesDir/home/bin bila perlu
    std::string exe_real = exe;
    {
        const char* fd = getenv("CK2_FILES_DIR");
        std::string home = fd ? (std::string(fd) + "/home") : workdir;
        std::string c = ensure_executable(exe, home);
        if (c.empty()) { LOGE("cannot make executable: %s", exe.c_str()); return -1; }
        exe_real = c;
        // PhysFS menolak symlink di komponen path: base dir diambil dari readlink("/proc/self/exe").
        // Arahkan ke ck2 asli di folder game supaya PhysFS memakai folder asli (tanpa symlink).
        setenv("CK2_REAL_EXE", exe.c_str(), 1);
    }

    // Env grafis: CK2 Linux = SDL2 + X11 → X server mini (M3) + gl4es/Zink.
    // (Belum aktif di M1; nilai di bawah adalah target kontrak runtime.)
    if (renderer == 1) {
        setenv("MESA_LOADER_DRIVER_OVERRIDE", "zink", 1);
        setenv("GALLIUM_DRIVER", "zink", 1);
    } else {
        unsetenv("MESA_LOADER_DRIVER_OVERRIDE");
        unsetenv("GALLIUM_DRIVER");
    }
    {
        const char* old = getenv("BOX64_LD_LIBRARY_PATH");
        std::string libs = (old && *old ? std::string(old) + ":" : std::string()) + workdir + ":" + exe_real.substr(0, exe_real.find_last_of('/'));
        setenv("BOX64_LD_LIBRARY_PATH", libs.c_str(), 1);
        setenv("LD_LIBRARY_PATH", libs.c_str(), 1);
    }
    {
        int w = 1280, h = 720;
        size_t xp = res.find('x');
        if (xp != std::string::npos) {
            w = atoi(res.substr(0, xp).c_str());
            h = atoi(res.substr(xp + 1).c_str());
        }
        if (w < 320) w = 1280;
        if (h < 240) h = 720;
        if (xs_start(w, h) != 0) LOGE("xs_start gagal");
    }
    setenv("DISPLAY", "127.0.0.1:0", 1);
    setenv("SDL_VIDEODRIVER", "x11", 1);
    setenv("SDL_AUDIODRIVER", "pulse", 1);
    setenv("SDL_TOUCH_MOUSE_EVENTS", "0", 1);   // sentuhan ditangani Ck2TouchHandler
    setenv("LIBGL_ES", "2", 1);                  // gl4es: target GLES 2
    setenv("LIBGL_GL", "21", 1);                 // gl4es: expose OpenGL 2.1
    setenv("LIBGL_NOERROR", "1", 1);
    setenv("LIBGL_FB", "2", 1);
    {
        const char* fd = getenv("CK2_FILES_DIR");
        std::string home = fd ? (std::string(fd) + "/home") : workdir;
        std::string ngl = native_gl_dir(home);
        setenv("CK2_NATIVE_LIBS", ngl.c_str(), 1);
        LOGI("native gl dir: %s", ngl.c_str());
    }
    std::string sflag = "-screen-fullscreen 0";
    std::string resflag = "-screen-width " + res.substr(0, res.find('x'))
                        + " -screen-height " + res.substr(res.find('x') + 1);
    std::string xflag = std::string("-nx") + (fullscreen ? "" : "");
    std::string rflag;

    // Bangun argv: box64 [args] <exe> [rflag] [res] [fullscreen] [extra]
    std::vector<std::string> args;
    args.push_back(g_box64_bin.empty() ? "box64" : g_box64_bin);
    args.push_back(exe_real);
    (void)rflag; (void)sflag; (void)resflag; (void)xflag;
    (void)renderer;
    // CK2 Linux tidak memakai flag Unity; argumen tambahan diteruskan apa adanya.
    // Argumen & resolusi final ditetapkan di M4 setelah binary game diperiksa.
    if (!extra_args.empty()) args.push_back(extra_args);

    std::vector<char*> argv;
    for (auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);

    LOGI("Launching: %s", exe_real.c_str());
    pid_t pid = fork();
    if (pid < 0) {
        LOGE("fork() gagal: %s", strerror(errno));
        return -1;
    }
    if (pid == 0) {
        // ─── Child ───
        if (!workdir.empty()) {
            if (chdir(workdir.c_str()) != 0)
                LOGE("chdir(%s) gagal", workdir.c_str());
        }
        execvp(argv[0], argv.data());
        LOGE("execvp gagal: %s", strerror(errno));
        _exit(127);
    }

    // ─── Parent ───
    g_pid = pid;
    LOGI("Box64 started, PID=%d", pid);
    return pid;
}

bool stop(int pid, bool force) {
    if (pid <= 0) return false;
    int sig = force ? SIGKILL : SIGTERM;
    if (kill(pid, sig) != 0) {
        // Coba bunuh seluruh process group
        kill(-pid, sig);
    }
    if (g_pid == pid) g_pid = -1;
    return true;
}

bool alive(int pid) {
    if (pid <= 0) return false;
    // kill(pid, 0) mengembalikan 0 kalau proses ada
    return kill(pid, 0) == 0;
}

int current_pid() { return g_pid; }



// ─── Salin binary ke penyimpanan internal bila tidak bisa di-exec (mis. /storage FUSE) ───
// /storage/emulated/0 dipasang dengan flag tanpa izin exec → box64 menolak "is not an executable file".
// Salinan ditaruh di home_dir/bin/<nama> lalu di-chmod 0755; data game tetap dibaca dari game_dir.
static std::string ensure_executable(const std::string& exe_path, const std::string& home_dir) {
    if (access(exe_path.c_str(), X_OK) == 0) return exe_path;
    std::string dir = home_dir + "/bin";
    mkdir(dir.c_str(), 0700);
    std::string name = exe_path.substr(exe_path.find_last_of('/') + 1);
    std::string dst = dir + "/" + name;
    struct stat st_src{}, st_dst{};
    if (stat(exe_path.c_str(), &st_src) == 0 && stat(dst.c_str(), &st_dst) == 0
        && st_src.st_size == st_dst.st_size && access(dst.c_str(), X_OK) == 0) {
        return dst;
    }
    FILE* in = fopen(exe_path.c_str(), "rb");
    if (!in) return "";
    FILE* out = fopen(dst.c_str(), "wb");
    if (!out) { fclose(in); return ""; }
    char buf[1 << 16];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) { fclose(in); fclose(out); unlink(dst.c_str()); return ""; }
    }
    fclose(in);
    fclose(out);
    chmod(dst.c_str(), 0755);

    // Cermin folder game: game sering mencari file relatif terhadap jalur
    // executable (/proc/self/exe → dst ini). Karena ck2 harus dijalankan dari
    // salinan di filesDir, pasang symlink untuk SEMUA isi folder game di sini
    // (common/, gfx/, settings.txt, dlc/, …) agar jalur exe tetap "benar".
    std::string src_dir = exe_path.substr(0, exe_path.find_last_of('/'));
    if (DIR* d = opendir(src_dir.c_str())) {
        struct dirent* e;
        while ((e = readdir(d)) != nullptr) {
            std::string nm = e->d_name;
            if (nm == "." || nm == ".." || nm == name) continue;
            std::string link = dir + "/" + nm;
            struct stat st{};
            if (lstat(link.c_str(), &st) != 0) symlink((src_dir + "/" + nm).c_str(), link.c_str());
        }
        closedir(d);
    }
    return access(dst.c_str(), X_OK) == 0 ? dst : "";
}

// ─── M3.1: jalankan binary x86_64 dengan cwd + env tambahan + timeout ───
std::string run_x64_cmd(const std::string& exe_path, const std::string& workdir,
                        const std::vector<std::string>& args,
                        const std::vector<std::pair<std::string, std::string>>& envs,
                        int timeout_ms) {
    if (g_box64_bin.empty() || access(g_box64_bin.c_str(), X_OK) != 0) {
        return "ERROR: box64 belum siap (" + g_box64_bin + ")";
    }
    if (access(exe_path.c_str(), R_OK) != 0) {
        return "ERROR: tidak bisa baca " + exe_path + ": " + strerror(errno);
    }
    int pfd[2];
    if (pipe(pfd) != 0) return std::string("ERROR: pipe() gagal: ") + strerror(errno);

    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]); close(pfd[1]);
        return std::string("ERROR: fork() gagal: ") + strerror(errno);
    }
    if (pid == 0) {
        dup2(pfd[1], STDOUT_FILENO);
        dup2(pfd[1], STDERR_FILENO);
        close(pfd[0]); close(pfd[1]);
        for (auto& kv : envs) setenv(kv.first.c_str(), kv.second.c_str(), 1);
        if (!workdir.empty()) { if (chdir(workdir.c_str()) != 0) { fprintf(stderr, "chdir(%s): %s\n", workdir.c_str(), strerror(errno)); _exit(126); } }
        std::vector<char*> argv;
        argv.push_back(const_cast<char*>(g_box64_bin.c_str()));
        argv.push_back(const_cast<char*>(exe_path.c_str()));
        for (auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        execv(g_box64_bin.c_str(), argv.data());
        fprintf(stderr, "execv(%s) gagal: %s\n", g_box64_bin.c_str(), strerror(errno));
        _exit(127);
    }

    close(pfd[1]);
    std::string out;
    char buf[4096];
    bool timed_out = false;
    std::string progress;
    int next_progress = 5000;
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (;;) {
        clock_gettime(CLOCK_MONOTONIC, &t1);
        int elapsed = (int)((t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000);
        int left = timeout_ms - elapsed;
        if (elapsed >= next_progress) {   // telemetri tiap 5 dtk: CPU vs X traffic
            next_progress += 5000;
            double cpu_total = 0; int nthr = 0, nrun = 0; char hst = '?';
            int tid = ck2_thread_summary(pid, &cpu_total, &nthr, &nrun, &hst);
            char xs[160] = {0};
            xs_stats(xs, sizeof(xs));
            char line[400];
            snprintf(line, sizeof(line), "[t+%ds] ck2 cpu=%.1fs threads=%d run=%d (terberat tid=%d state=%c) | xs: %s\n",
                     elapsed / 1000, cpu_total, nthr, nrun, tid, hst, xs);
            progress += line;
        }
        if (left <= 0) { timed_out = true; break; }
        struct pollfd p{ pfd[0], POLLIN, 0 };
        int pr = poll(&p, 1, left > 500 ? 500 : left);
        if (pr == 0) continue;   // poll habis 500ms: bukan timeout total, lanjut (elapsed dicek di atas)
        if (pr < 0) { if (errno == EINTR) continue; break; }
        ssize_t n = read(pfd[0], buf, sizeof(buf));
        if (n <= 0) break;
        if (out.size() < 128 * 1024) out.append(buf, (size_t)n);
    }
    if (timed_out) {
        // Diagnosa: sinyal SIGSEGV memicu handler box64 → cetak x64pc/fungsi/registers
        // + "EmulatedBT" (backtrace guest, perlu BOX64_SHOWBT=1) sebelum proses mati.
        double hc = 0; int hthr = 0, hrun = 0; char hst = '?';
        int tid = ck2_thread_summary(pid, &hc, &hthr, &hrun, &hst);
        progress += "[sampler] dump guest tid=" + std::to_string(tid) + " state=" + hst +
                    " cpu=" + std::to_string(hc).substr(0,5) + "s\n";
        if (tid > 0) kill((pid_t)tid, SIGSEGV);
        else kill(pid, SIGSEGV);
        struct timespec tw0, tw1;
        clock_gettime(CLOCK_MONOTONIC, &tw0);
        for (;;) {   // kumpulkan output dump maks 3 dtk
            struct pollfd p2{ pfd[0], POLLIN, 0 };
            int pr = poll(&p2, 1, 200);
            if (pr > 0) {
                ssize_t n = read(pfd[0], buf, sizeof(buf));
                if (n <= 0) break;
                if (out.size() < 128 * 1024) out.append(buf, (size_t)n);
                clock_gettime(CLOCK_MONOTONIC, &tw0);   // reset: tunggu output berikut
                continue;
            }
            if (pr < 0 && errno == EINTR) continue;
            clock_gettime(CLOCK_MONOTONIC, &tw1);
            if ((tw1.tv_sec - tw0.tv_sec) * 1000 + (tw1.tv_nsec - tw0.tv_nsec) / 1000000 > 3000) break;
        }
        kill(pid, SIGKILL);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    close(pfd[0]);

    std::string res;
    if (timed_out) res = "TIMEOUT (> " + std::to_string(timeout_ms / 1000) + " dtk) — proses dihentikan\n";
    else if (WIFEXITED(status)) res = "exit=" + std::to_string(WEXITSTATUS(status)) + "\n";
    else if (WIFSIGNALED(status)) res = "signal=" + std::to_string(WTERMSIG(status)) + "\n";
    else res = "status=?\n";
    res += out;
    if (res.size() > 120 * 1024) res.resize(120 * 1024);
    if (!progress.empty()) res += "\n[progres]\n" + progress;
    if (res.size() > 132 * 1024) res.resize(132 * 1024);
    return res;
}

// Daftar lib yang harus diemulasikan (bukan di-wrap ke native): X11 + GL + audio + util.
static const char* EMULATED_LIBS =
    "libGL.so.1:libGLU.so.1:libGLX.so.0:libX11-xcb.so.1:libX11.so.6:libXau.so.6:libXcomposite.so.1:libXcursor.so.1:libXdamage.so.1:libXdmcp.so.6:libXext.so.6:libXfixes.so.3:libXi.so.6:libXinerama.so.1:libXrandr.so.2:libXrender.so.1:libXss.so.1:libXtst.so.6:libXxf86vm.so.1:libasound.so.2:libpulse-simple.so.0:libpulse.so.0:libxcb.so.1:libbsd.so.0:libuuid.so.1:libz.so.1:libnsl.so.1:libutil.so.1";


// ─── M3.4: lib native Android dengan nama glibc (libEGL.so.1, libGLESv2.so.2) ───
// box64 me-wrap libEGL/libGLESv2 Android (gl4es butuh keduanya), tapi bionic
// hanya punya libEGL.so / libGLESv2.so. Symlink di dir sendiri lalu box64
// diarahkan lewat env CK2_NATIVE_LIBS (patch wrappedlib_init.h).
static std::string native_gl_dir(const std::string& home_dir) {
    std::string dir = home_dir + "/nativegl";
    mkdir(dir.c_str(), 0700);
    struct { const char* link; const char* target; } pairs[] = {
        {"libEGL.so.1", "/system/lib64/libEGL.so"},
        {"libGLESv2.so.2", "/system/lib64/libGLESv2.so"},
        {"libGLESv1_CM.so.1", "/system/lib64/libGLESv1_CM.so"},
    };
    for (auto& pr : pairs) {
        std::string ln = dir + "/" + pr.link;
        unlink(ln.c_str());
        if (access(pr.target, R_OK) == 0) symlink(pr.target, ln.c_str());
    }
    return dir;
}

// ─── M3.1: uji ck2 dengan rootfs glibc guest (tanpa X server) ───
std::string run_ck2_test(const std::string& game_dir, const std::string& lib_dir,
                         const std::string& home_dir, int timeout_sec) {
    std::string xs_log = home_dir + "/../xs.log";
    setenv("XS_LOG", xs_log.c_str(), 1);
    if (xs_start(1280, 720) != 0) LOGE("xs_start gagal");
    std::string probe = xs_probe() + "\n";
    std::string exe = ensure_executable(game_dir + "/ck2", home_dir);
    if (exe.empty()) {
        return "ERROR: tidak bisa menyalin ck2 ke penyimpanan internal (akses/tulis gagal)\n";
    }
    std::string libs = lib_dir + ":" + game_dir + ":" + exe.substr(0, exe.find_last_of('/'));
    std::string ngl = native_gl_dir(home_dir);
    std::vector<std::pair<std::string, std::string>> envs = {
        {"BOX64_LD_LIBRARY_PATH", libs},
        {"LD_LIBRARY_PATH", libs},
        // Lib-lib ini di-box64 "wrapped" ke versi native Android yang TIDAK ada (libX11/libGL/libasound…),
        // jadi paksa box64 mengemulasikan versi guest x86_64 dari rootfs.
        {"BOX64_EMULATED_LIBS", EMULATED_LIBS},
        // Utamakan versi guest (emulasi) tiap lib yang ADA di rootfs; lib yang tidak ada
        // (libEGL/libGLESv2 nanti) tetap di-wrap ke versi native Android.
        {"BOX64_PREFER_EMULATED", "1"},
        {"BOX64_PATH", libs},
        {"HOME", home_dir},
        {"XDG_DATA_HOME", home_dir + "/.local/share"},
        {"XDG_CONFIG_HOME", home_dir + "/.config"},
        {"TMPDIR", home_dir + "/tmp"},
        {"DISPLAY", "127.0.0.1:0"},
        {"BOX64_NOBANNER", "0"},
        {"BOX64_LOG", "1"},   // diagnostik: cetak baris "Error loading needed lib X"
        {"CK2_NATIVE_LIBS", ngl},        // libEGL.so.1 / libGLESv2.so.2 -> /system/lib64
        {"LIBGL_FB", "2"},               // gl4es: framebuffer + FBO, blit ke window X (XPutImage)
        {"LIBGL_ES", "2"},               // gl4es: backend GLES2
        {"LIBGL_GL", "21"},              // gl4es: ekspos OpenGL 2.1
        {"LIBGL_NOERROR", "1"},
        {"BOX64_SHOWSEGV", "1"},
        {"BOX64_SHOWBT", "1"},  // dump backtrace guest saat sinyal (diagnosa timeout),
        // PhysFS menolak path yang mengandung symlink (base dir diambil dari /proc/self/exe).
        // Redirect readlink("/proc/self/exe") ke ck2 di folder game asli (tanpa symlink).
        {"CK2_REAL_EXE", game_dir + "/ck2"},
    };
    std::vector<std::string> args;
    std::string out = probe + run_x64_cmd(exe, game_dir, args, envs, timeout_sec * 1000);
    {
        // tempelkan log X server mini (kalau ada) ke hasil tes
        std::string xs;
        FILE *f = fopen(xs_log.c_str(), "r");
        if (f) {
            char b[1024]; size_t n;
            while ((n = fread(b, 1, sizeof(b), f)) > 0) {
                xs.append(b, n);
                if (xs.size() > 8192) break;
            }
            fclose(f);
        }
        out += "\n[xserver log]\n" + (xs.empty() ? std::string("(kosong)") : xs);
    }
    return out;
}

} // namespace box64

// ─── Uji jalan: jalankan ELF x86_64 (hello) lewat box64, tangkap output & exit code ───
// Dipakai tombol "Tes box64" (M2). Mengembalikan string "exit=<kode>\n<output>".
// Batas waktu 15 detik; bila lewat, child di-kill dan dilaporkan "TIMEOUT".
namespace box64 {

std::string run_x64(const std::string& exe_path, const std::string& arg1) {
    if (g_box64_bin.empty() || access(g_box64_bin.c_str(), X_OK) != 0) {
        return "ERROR: box64 belum siap (" + g_box64_bin + ")";
    }
    int pfd[2];
    if (pipe(pfd) != 0) {
        return std::string("ERROR: pipe() gagal: ") + strerror(errno);
    }

    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]); close(pfd[1]);
        return std::string("ERROR: fork() gagal: ") + strerror(errno);
    }
    if (pid == 0) {
        // child
        dup2(pfd[1], STDOUT_FILENO);
        dup2(pfd[1], STDERR_FILENO);
        close(pfd[0]); close(pfd[1]);
        const char* bin = g_box64_bin.c_str();
        const char* exe = exe_path.c_str();
        const char* a1 = arg1.empty() ? nullptr : arg1.c_str();
        if (a1) {
            execl(bin, bin, exe, a1, (char*)nullptr);
        } else {
            execl(bin, bin, exe, (char*)nullptr);
        }
        fprintf(stderr, "execl(%s) gagal: %s\n", bin, strerror(errno));
        _exit(127);
    }

    close(pfd[1]);
    std::string out;
    char buf[4096];
    bool timed_out = false;
    // Baca stdout secara non-blocking dengan tenggat 15 dtk.
    for (;;) {
        struct pollfd p{ pfd[0], POLLIN, 0 };
        int pr = poll(&p, 1, 15000);
        if (pr == 0) { timed_out = true; break; }
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        ssize_t n = read(pfd[0], buf, sizeof(buf));
        if (n <= 0) break;   // EOF
        if (out.size() < 64 * 1024) out.append(buf, (size_t)n);
    }
    if (timed_out) {
        kill(pid, SIGKILL);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    close(pfd[0]);

    std::string res;
    if (timed_out) {
        res = "TIMEOUT (>15s)\n";
    } else if (WIFEXITED(status)) {
        res = "exit=" + std::to_string(WEXITSTATUS(status)) + "\n";
    } else if (WIFSIGNALED(status)) {
        res = "signal=" + std::to_string(WTERMSIG(status)) + "\n";
    } else {
        res = "status=?\n";
    }
    res += out;
    if (res.size() > 64 * 1024) res.resize(64 * 1024);
    return res;
}

} // namespace box64
