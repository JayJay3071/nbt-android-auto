#define CAR_PHONE_CLAIM "claim"
#define CAR_PHONE_READY "ready"
#define CAR_PHONE_YIELDED "yielded"
#define PHONE_WINDOW_PATHS "usb-window"
#define main aa_program_main
#include "../src/android_auto/nbt_native_service.c"
#undef main
#include <assert.h>

static void put_pid(const char* path, int pid)
{
    FILE* f = fopen(path, "w");
    assert(f);
    assert(fprintf(f, "%d\n", pid) > 0);
    assert(fclose(f) == 0);
}

int main(int argc, char** argv)
{
    char dir[] = "/tmp/nbt-aa-handoff-XXXXXX";
    int st, i;
    pid_t child, owner;
    if (argc == 2 && !strcmp(argv[1], "--service")) {
        signal(SIGUSR1, yield_phone);
        put_pid("service.lock", getpid());
        put_pid(CAR_PHONE_READY, getpid());
        while (!phone_yield) pause();
        wait_car_phone();
        return wait_phone_window() ? 0 : 1;
    }
    assert(mkdtemp(dir) && chdir(dir) == 0);
    assert(!car_phone_running());
    put_pid(CAR_PHONE_CLAIM, getpid());
    assert(car_phone_running());
    child = fork();
    assert(child >= 0);
    if (!child) {
        alarm(10);
        wait_car_phone();
        _exit(0);
    }
    for (i = 0; i < 100 && access(CAR_PHONE_YIELDED, F_OK) != 0; ++i) usleep(10000);
    assert(i < 100 && waitpid(child, &st, WNOHANG) == 0);
    assert(unlink(CAR_PHONE_CLAIM) == 0);
    assert(waitpid(child, &st, 0) == child && WIFEXITED(st) && WEXITSTATUS(st) == 0);
    assert(access(CAR_PHONE_YIELDED, F_OK) != 0);
    owner = fork();
    assert(owner >= 0);
    if (!owner) for (;;) pause();
    put_pid(CAR_PHONE_CLAIM, owner);
    assert(car_phone_running());
    child = fork();
    assert(child >= 0);
    if (!child) {
        alarm(10);
        wait_car_phone();
        _exit(0);
    }
    for (i = 0; i < 100 && access(CAR_PHONE_YIELDED, F_OK) != 0; ++i) usleep(10000);
    assert(i < 100 && waitpid(child, &st, WNOHANG) == 0);
    assert(kill(owner, SIGTERM) == 0 && waitpid(owner, &st, 0) == owner);
    assert(waitpid(child, &st, 0) == child && WIFEXITED(st) && WEXITSTATUS(st) == 0);
    assert(!car_phone_running() && access(CAR_PHONE_YIELDED, F_OK) != 0);
    assert(unlink(CAR_PHONE_CLAIM) == 0);
    if (geteuid() != 0) {
        int fd = open("usb-window", O_WRONLY | O_CREAT | O_TRUNC, 0600);
        assert(fd >= 0 && close(fd) == 0 && chmod("usb-window", 0) == 0);
        assert(phone_window_released() == 0);
        child = fork();
        assert(child >= 0);
        if (!child) {
            usleep(200000);
            _exit(chmod("usb-window", 0600) == 0 ? 0 : 1);
        }
        assert(wait_phone_window());
        assert(waitpid(child, &st, 0) == child && WIFEXITED(st) && WEXITSTATUS(st) == 0);
        assert(unlink("usb-window") == 0);
    }
    assert(chdir("/") == 0 && rmdir(dir) == 0);
    puts("Android Auto handoff: release, completion and dead owner: OK");
    return 0;
}
