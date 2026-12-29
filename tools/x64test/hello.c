/*
 * hello.c — program uji x86_64 statik super kecil (tanpa libc) untuk M2.
 *
 * Dikompilasi di CI (ubuntu x86_64):
 *   gcc -nostdlib -static -Os -fno-stack-protector -fno-pie -no-pie \
 *       -Wl,-e,_start -o app/src/main/assets/x64test/hello tools/x64test/hello.c
 *
 * Dijalankan oleh box64 di dalam app: harus mencetak
 *   "hello from x86_64 via box64" lalu keluar dengan kode 0.
 * Argumen ke-1 (opsional): kode keluar yang diminta (0..255).
 */

static long sys_write(long fd, const void* buf, long n) {
    long r;
    __asm__ volatile("syscall"
                     : "=a"(r)
                     : "a"(1), "D"(fd), "S"(buf), "d"(n)
                     : "rcx", "r11", "memory");
    return r;
}

static void sys_exit(long code) {
    __asm__ volatile("syscall" : : "a"(60), "D"(code) : "rcx", "r11", "memory");
    __builtin_unreachable();
}

/* Argumen dari kernel saat proses dimulai: [rsp] = argc, [rsp+8] = argv[0], ... */
static int parse_uint(const char* s) {
    int v = 0;
    if (!s) return 0;
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); s++; }
    return v & 0xff;
}

void _start(void) {
    long* sp;
    __asm__ volatile("mov %%rsp, %0" : "=r"(sp));

    long argc = sp[0];
    const char* arg = 0;
    if (argc > 1) {
        const char** argv = (const char**)(sp + 1);
        arg = argv[1];
    }

    const char msg[] = "hello from x86_64 via box64\n";
    sys_write(1, msg, (long)(sizeof(msg) - 1));

    sys_exit(parse_uint(arg));
}