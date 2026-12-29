/*
 * hello.c — program uji x86_64 statik super kecil (tanpa libc) untuk M2.
 *
 * Dikompilasi di CI (ubuntu x86_64):
 *   gcc -nostdlib -static -Os -fno-stack-protector -fno-pie -no-pie \
 *       -Wl,-e,_start -o app/src/main/assets/x64test/hello tools/x64test/hello.c
 *
 * Dijalankan oleh box64 di dalam app: harus mencetak
 *   "hello from x86_64 via box64" lalu keluar dengan kode 0.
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

void _start(void) {
    const char msg[] = "hello from x86_64 via box64\n";
    sys_write(1, msg, (long)(sizeof(msg) - 1));
    sys_exit(0);
}