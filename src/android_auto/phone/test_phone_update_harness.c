/* A simulated NBT Updater for phone_update.c on the PC (test_phone_update.py): answers GET from a payload folder,
 * prints what the head unit sends it. */
#include "phone_update.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static unsigned char q[1 << 23];
static unsigned qn, qat;
static int hello;
static const char* base;
static int io(void* c, int input, unsigned char* d, unsigned* size)
{
    (void)c;
    if (input) {
        unsigned n;
        if (!hello) {
            hello = 1;
            *size = (unsigned)sprintf((char*)d, "NBTUPD1 test\n");
            return 1;
        }
        n = qn - qat;
        if (n > *size)
            n = *size;
        memcpy(d, q + qat, n);
        qat += n;
        *size = n;
        return n ? 1 : 0;
    }
    if (*size > 4 && !memcmp(d, "GET ", 4)) {
        char name[256], path[512];
        unsigned long n = 0;
        FILE* f;
        snprintf(name, sizeof(name), "%.*s", (int)(*size - 5), (char*)d + 4);
        snprintf(path, sizeof(path), "%s/%s", base, name);
        qn = qat = 0;
        if ((f = fopen(path, "rb"))) {
            n = fread(q + 4, 1, sizeof(q) - 4, f);
            fclose(f);
        }
        q[0] = (unsigned char)(n >> 24); q[1] = (unsigned char)(n >> 16); q[2] = (unsigned char)(n >> 8); q[3] = (unsigned char)n;
        qn = 4 + (unsigned)n;
    } else
        fwrite(d, 1, *size, stdout);
    return 1;
}
int main(int argc, char** argv)
{
    int r;
    if (argc != 2)
        return 2;
    base = argv[1];
    r = nbt_update_run(io, 0);
    printf("result %d\n", r);
    return r;
}
