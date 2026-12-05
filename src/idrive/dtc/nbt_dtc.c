/* nbt_dtc - read / clear the fault memory (DTCs) of the car's control units from the head unit.
 * UDS over HSFZ port 6801 (as nbt_reset): ReadDTCInformation 19 02 0C (reportDTCByStatusMask), ClearDiagnosticInformation
 * 14 FF FF FF (all groups).
 *   nbt_dtc read  [ip]     every control unit's stored codes, one summary line per unit with codes
 *   nbt_dtc clear [ip]     clears every unit's fault memory, then reads again
 * Address: ip, else the file dtc.gateway in the package, else a gateway among the head unit's network neighbours (saved
 * to that file), else whoever answers the HSFZ vehicle identification broadcast (UDP 6811), else the head unit's own
 * port 127.0.0.1, which reaches only the units on MOST (car 2026-11-25: 37
 * amplifier, 60 cluster, 63 head unit; everything else answers "unknown target"); then a probe report goes to
 * logs/dtc-probe.txt. Through the gateway (car 2026-11-25,
 * laptop on the ENET port) all 36 units answer.
 * Output: plain lines for iDrive's Car Panel (logs into /fs/ram3/nbt-dtc.txt via the plugin): one line per code,
 * "<unit>: <code> <text>", then a tab and the details (status, module) for the code's page.
 * Texts: dtc-texts.txt in the package (built from the user's own ISTA / EDIABAS data by the installer or
 * tools/build_dtc_texts.py, BMW's texts, so not in the repository): the units of every F / G / i car by address + SGBD
 * index (22 F150) -> ECU type, the types' names and their codes' texts. Else dtc-own.txt (src/idrive/dtc/
 * dtc-own-texts.txt, our own words): unit names and short texts for common codes. Without either, this car's units
 * (kUnits) and codes without text.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/time.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>

#define TESTER 0xF4
#define GATEWAY_FILE "/var/opt/hmi/data/rw/NbtAndroidAutoRT/dtc.gateway"   /* not "gateway": nbt_reset's */
#ifndef TEXTS_FILE
#define TEXTS_FILE "/var/opt/hmi/data/rw/NbtAndroidAutoRT/dtc-texts.txt"
#endif
#ifndef OWN_FILE
#define OWN_FILE "/var/opt/hmi/data/rw/NbtAndroidAutoRT/dtc-own.txt"
#endif

/* this car's units (gateway scan 2026-11-25); names from PSdZData 4.62.35 (F001 series: logical links "NAME_<addr>_<bus>"
 * and the base variants' long names), shortened to English */
static const struct { unsigned char addr; const char *name; } kUnits[] = {
    {0x01, "ACSM airbag"}, {0x06, "TRSVC side camera"}, {0x10, "ZGW gateway"}, {0x12, "DME engine"},
    {0x13, "DME engine 2"}, {0x17, "EKPM fuel pump"}, {0x18, "EGS gearbox"}, {0x1C, "ICM chassis"},
    {0x20, "RDC tyre pressure"}, {0x29, "DSC stability"}, {0x2A, "EMF parking brake"}, {0x2B, "HSR rear steering"},
    {0x35, "TBX touchpad"}, {0x37, "AMP amplifier"}, {0x3D, "HUD head-up display"}, {0x3F, "ASD active sound"},
    {0x40, "CAS car access"}, {0x41, "TMS headlight driver"}, {0x42, "TMS headlight driver"},
    {0x43, "LHM LED headlight"}, {0x44, "LHM LED headlight"}, {0x56, "FZD roof"}, {0x5E, "GWS gear selector"},
    {0x5F, "FLA high-beam assist"}, {0x60, "KOMBI cluster"}, {0x61, "TCB telematics"}, {0x63, "HU head unit"},
    {0x64, "PDC parking sensors"}, {0x67, "ZBE iDrive controller"}, {0x6B, "HKL tailgate"}, {0x6D, "FAS driver seat"},
    {0x6E, "BFS passenger seat"}, {0x72, "FRM footwell"}, {0x76, ""}, {0x78, "IHKA climate"}, {0x79, "FKA rear climate"},
    {0x86, ""},
};

static int wait_fd(int fd, int write, int ms)
{
    fd_set set;
    struct timeval tv;
    FD_ZERO(&set);
    FD_SET(fd, &set);
    tv.tv_sec = ms / 1000;
    tv.tv_usec = (ms % 1000) * 1000;
    return select(fd + 1, write ? NULL : &set, write ? &set : NULL, NULL, &tv);
}

static int read_exact(int s, unsigned char *b, int n, int ms)
{
    int got = 0;
    while (got < n) {
        int r;
        if (wait_fd(s, 0, ms) <= 0) return -1;
        r = read(s, b + got, n - got);
        if (r <= 0) return -1;
        got += r;
    }
    return 0;
}

static int connect_to(const char *ip, int ms)
{
    struct sockaddr_in a;
    int err = 0, flags, one = 1, s = socket(AF_INET, SOCK_STREAM, 0);
    socklen_t elen = sizeof(err);
    if (s < 0) return -1;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons(6801);
    a.sin_addr.s_addr = inet_addr(ip);
    flags = fcntl(s, F_GETFL, 0);
    fcntl(s, F_SETFL, flags | O_NONBLOCK);
    if ((connect(s, (struct sockaddr *)&a, sizeof(a)) < 0 && errno != EINPROGRESS) || wait_fd(s, 1, ms) <= 0 ||
        getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &elen) < 0 || err) {
        close(s);
        return -1;
    }
    fcntl(s, F_SETFL, flags);
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));   /* ~110 small requests */
    return s;
}

/* one UDS request to target; the response's UDS bytes into out (0 = none: no answer / unknown target) */
/* first-answer wait after the gateway's ack: absent units never answer (car 2026-11-25: 39 of 108 addresses), present
 * ones in < 50 ms; after a responsePending 3 s */
static int g_first_ms = 500;

static int uds(int s, unsigned char target, const unsigned char *req, int n, unsigned char *out, int size)
{
    unsigned char msg[64], hdr[6], body[1024];
    int tries, wait = 3000;
    msg[0] = 0; msg[1] = 0; msg[2] = 0; msg[3] = (unsigned char)(n + 2);
    msg[4] = 0; msg[5] = 1; msg[6] = TESTER; msg[7] = target;
    memcpy(msg + 8, req, (size_t)n);
    if (write(s, msg, (size_t)(n + 8)) != n + 8) return -1;
    for (tries = 0; tries < 20; ++tries) {
        unsigned len, ctrl;
        if (read_exact(s, hdr, 6, wait) < 0) return 0;
        len = ((unsigned)hdr[0] << 24) | ((unsigned)hdr[1] << 16) | ((unsigned)hdr[2] << 8) | hdr[3];
        ctrl = ((unsigned)hdr[4] << 8) | hdr[5];
        if (len > sizeof(body) || read_exact(s, body, (int)len, 3000) < 0) return -1;
        if (ctrl == 0x0002) { wait = g_first_ms; continue; }    /* the gateway's ack of our request */
        if (ctrl == 0x0001 && len >= 1 && body[0] != target) continue;   /* a late answer to an earlier request */
        if (ctrl != 0x0001 || len < 3) return 0;                 /* e.g. 0x43: no such target */
        if (len >= 5 && body[2] == 0x7F && body[4] == 0x78) { wait = 3000; continue; }   /* responsePending */
        if ((int)len - 2 > size) len = (unsigned)size + 2;
        memcpy(out, body + 2, len - 2);
        return (int)len - 2;
    }
    return 0;
}

/* a working diagnostic port: argument, gateway file, ARP table (saved when it answers), the head unit itself */
/* a socket to ip if the gateway (10) answers there (it routes to every unit); saved to GATEWAY_FILE */
static int try_gateway(const char *ip, int ms)
{
    static const unsigned char vin[3] = {0x22, 0xF1, 0x90};
    unsigned char r[64];
    int s = connect_to(ip, ms);
    if (s < 0) return -1;
    if (uds(s, 0x10, vin, 3, r, sizeof(r)) > 0 && r[0] == 0x62) {
        FILE *g = fopen(GATEWAY_FILE, "w");
        if (g) { fprintf(g, "%s\n", ip); fclose(g); }
        return s;
    }
    close(s);
    return -1;
}

/* the head unit's IPv4 interfaces from ifconfig: address, broadcast, netmask (car 2026-11-25: sta0 160.48.199.99/25 and
 * vlan0 169.254.199.99/16 on the car's Ethernet, link up without a cable; 255.255.255.255 leaves by the default route) */
#define MAX_IF 12
static struct { char addr[20], bcast[20]; unsigned long mask; } g_if[MAX_IF];
static int g_nif;
static void load_interfaces(void)
{
    char line[200];
    FILE *p = popen("ifconfig -a 2>/dev/null", "r");
    g_nif = 0;
    if (!p) return;
    while (fgets(line, sizeof(line), p) && g_nif < MAX_IF) {
        char a[20], b[20] = "";
        unsigned long m = 0;
        const char *bc = strstr(line, "broadcast ");
        if (sscanf(line, " inet %19s netmask %lx", a, &m) != 2 || !strncmp(a, "127.", 4)) continue;
        if (bc) sscanf(bc + 10, "%19s", b);
        if (!b[0]) continue;
        snprintf(g_if[g_nif].addr, sizeof(g_if[0].addr), "%s", a);
        snprintf(g_if[g_nif].bcast, sizeof(g_if[0].bcast), "%s", b);
        g_if[g_nif++].mask = m;
    }
    pclose(p);
}

/* HSFZ vehicle identification (UDP 6811, control word 0x0011), sent from every interface to its broadcast address and
 * 255.255.255.255: the addresses that answer, space-separated */
static void udp_discover(char *found, size_t size, FILE *report)
{
    static const unsigned char req[6] = {0, 0, 0, 0, 0x00, 0x11};
    int socks[MAX_IF], n = 0, i, k;
    size_t used = 0;
    found[0] = 0;
    load_interfaces();
    for (i = 0; i < g_nif; ++i) {
        const char *to[2];
        struct sockaddr_in a;
        int one = 1, s = socket(AF_INET, SOCK_DGRAM, 0);
        if (s < 0) continue;
        setsockopt(s, SOL_SOCKET, SO_BROADCAST, &one, sizeof(one));
        memset(&a, 0, sizeof(a));
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = inet_addr(g_if[i].addr);
        if (bind(s, (struct sockaddr *)&a, sizeof(a)) < 0) {
            if (report) fprintf(report, "udp bind %s: %s\n", g_if[i].addr, strerror(errno));
            close(s);
            continue;
        }
        to[0] = g_if[i].bcast;
        to[1] = "255.255.255.255";
        a.sin_port = htons(6811);
        for (k = 0; k < 2; ++k) {
            a.sin_addr.s_addr = inet_addr(to[k]);
            if (sendto(s, req, sizeof(req), 0, (struct sockaddr *)&a, sizeof(a)) < 0 && report)
                fprintf(report, "udp 6811 %s -> %s: %s\n", g_if[i].addr, to[k], strerror(errno));
        }
        socks[n++] = s;
    }
    /* also unbound to the link-local broadcast, as iDriveDeck does (bound to vlan0 it failed: No route to host) */
    if (n < MAX_IF) {
        int one = 1, s = socket(AF_INET, SOCK_DGRAM, 0);
        struct sockaddr_in a;
        if (s >= 0) {
            setsockopt(s, SOL_SOCKET, SO_BROADCAST, &one, sizeof(one));
            memset(&a, 0, sizeof(a));
            a.sin_family = AF_INET;
            a.sin_port = htons(6811);
            a.sin_addr.s_addr = inet_addr("169.254.255.255");
            if (sendto(s, req, sizeof(req), 0, (struct sockaddr *)&a, sizeof(a)) < 0 && report)
                fprintf(report, "udp 6811 unbound -> 169.254.255.255: %s\n", strerror(errno));
            socks[n++] = s;
        }
    }
    for (i = 0; i < n; ++i) {
        while (wait_fd(socks[i], 0, i ? 300 : 1500) > 0) {
            unsigned char b[256];
            struct sockaddr_in from;
            socklen_t flen = sizeof(from);
            int r = (int)recvfrom(socks[i], b, sizeof(b), 0, (struct sockaddr *)&from, &flen);
            const char *ip = inet_ntoa(from.sin_addr);
            if (r <= 0) break;
            if (report) fprintf(report, "udp 6811 answer from %s, %d bytes, control %02X%02X\n", ip, r, r > 5 ? b[4] : 0, r > 5 ? b[5] : 0);
            if (r >= 6 && !strstr(found, ip) && used + strlen(ip) + 2 < size)
                used += (size_t)snprintf(found + used, size - used, "%s ", ip);
        }
        close(socks[i]);
    }
}

/* every host of the small (/24 and smaller) networks the head unit is on, TCP 6801: the first one that is a gateway */
static int scan_gateway(char *ip_out, size_t size, FILE *report)
{
    int i;
    for (i = 0; i < g_nif; ++i) {
        unsigned long net = ntohl(inet_addr(g_if[i].addr)) & g_if[i].mask, own = ntohl(inet_addr(g_if[i].addr)), h;
        if (g_if[i].mask < 0xFFFFFF00UL || !strncmp(g_if[i].addr, "172.16.", 7)) continue;   /* not the phone's Wi-Fi */
        for (h = net + 1; h < (net | (~g_if[i].mask & 0xFFFFFFFFUL)); ++h) {
            struct in_addr in;
            int s;
            if (h == own) continue;
            in.s_addr = htonl(h);
            snprintf(ip_out, size, "%s", inet_ntoa(in));
            if ((s = connect_to(ip_out, 150)) < 0) continue;
            close(s);
            if (report) fprintf(report, "tcp 6801 open at %s\n", ip_out);
            if ((s = try_gateway(ip_out, 1000)) >= 0) return s;
        }
    }
    ip_out[0] = 0;
    return -1;
}

/* without the gateway (user 2026-11-25: no laptop on the ENET port = only 37, 60, 63): what the head unit sees, for the
 * next log pull (logs/dtc-probe.txt in the package) */
static int probe_report(char *gw, size_t gwsize)
{
    static const char *const kCmds[] = {"ifconfig -a", "netstat -rn -f inet", "netstat -an -f inet",
                                        "ls /dev", "pidin -f an | grep -i -e can -e diag -e ioc -e gw -e vehicle -e hsfz"};
    static const unsigned char vin[3] = {0x22, 0xF1, 0x90};
    char found[256];
    struct stat st;
    unsigned i;
    int s;
    FILE *f;
    const char *path = "/var/opt/hmi/data/rw/NbtAndroidAutoRT/logs/dtc-probe.txt";
    gw[0] = 0;
    f = fopen(path, stat(path, &st) == 0 && st.st_size > 262144 ? "w" : "a");
    if (!f) return -1;
    fprintf(f, "=== nbt_dtc probe, no gateway (%ld)\n", (long)time(0));
    for (i = 0; i < sizeof(kCmds) / sizeof(kCmds[0]); ++i) {
        char cmd[200], line[200];
        FILE *p;
        snprintf(cmd, sizeof(cmd), "%s 2>&1", kCmds[i]);
        fprintf(f, "--- %s\n", kCmds[i]);
        if (!(p = popen(cmd, "r"))) continue;
        while (fgets(line, sizeof(line), p)) fputs(line, f);
        pclose(p);
    }
    udp_discover(found, sizeof(found), f);
    fprintf(f, "udp 6811 answers: %s\n", found[0] ? found : "none");
    /* the head unit's own port with other testers and the functional address */
    if ((s = connect_to("127.0.0.1", 1500)) >= 0) {
        static const unsigned char targets[] = {0x10, 0x40, 0x72, 0xDF};
        for (i = 0; i < sizeof(targets); ++i) {
            unsigned char r[64];
            int n = uds(s, targets[i], vin, 3, r, sizeof(r));
            fprintf(f, "127.0.0.1 target %02X 22 F190: %s (%d bytes, first %02X)\n", targets[i],
                    n > 0 && r[0] == 0x62 ? "ANSWER" : "no answer", n, n > 0 ? r[0] : 0);
        }
        close(s);
    }
    s = scan_gateway(gw, gwsize, f);
    fprintf(f, "tcp 6801 scan: %s\n", s >= 0 ? gw : "no gateway");
    fclose(f);
    return s;
}

static int open_port(const char *arg, char *used, size_t size)
{
    char ip[64] = "", found[256], *p;
    int s;
    FILE *f;
    if (arg) {
        snprintf(used, size, "%s", arg);
        return connect_to(arg, 3000);
    }
    if ((f = fopen(GATEWAY_FILE, "r"))) {
        if (fscanf(f, "%63s", ip) != 1) ip[0] = 0;
        fclose(f);
        if (ip[0] && (s = connect_to(ip, 1500)) >= 0) { snprintf(used, size, "gateway %s", ip); return s; }
    }
    /* the head unit has no arp; its neighbours are the routing table's link-layer entries (flag L, a MAC as gateway) */
    if ((f = popen("netstat -rn -f inet 2>/dev/null", "r"))) {
        char line[160];
        while (fgets(line, sizeof(line), f)) {
            char dst[32], via[32], flags[16];
            if (sscanf(line, "%31s %31s %15s", dst, via, flags) != 3 || !strchr(flags, 'L') || !strchr(via, ':')) continue;
            if ((s = try_gateway(dst, 500)) >= 0) {
                snprintf(used, size, "gateway %s (found)", dst);
                pclose(f);
                return s;
            }
        }
        pclose(f);
    }
    /* iDriveDeck's gateway address on NBT EVO cars with an internal link to the gateway (source/native/src/common) */
    if ((s = try_gateway("169.254.21.3", 1000)) >= 0) { snprintf(used, size, "gateway 169.254.21.3"); return s; }
    /* whoever answers the HSFZ vehicle identification broadcast (a gateway with an address of its own, no laptop) */
    udp_discover(found, sizeof(found), 0);
    for (p = strtok(found, " "); p; p = strtok(0, " "))
        if ((s = try_gateway(p, 1000)) >= 0) { snprintf(used, size, "gateway %s (broadcast)", p); return s; }
    if ((s = probe_report(ip, sizeof(ip))) >= 0) { snprintf(used, size, "gateway %s (scan)", ip); return s; }
    snprintf(used, size, "head unit only (no gateway: cluster, amplifier, head unit)");
    return connect_to("127.0.0.1", 1500);
}

static char g_lines[65536];
static size_t g_used;

/* dtc-texts.txt's "U <addr> <index> <type>" and "N <type>|<name>" lines (they come before the "C" lines) */
#define MAX_U 1024
#define MAX_N 1024
static struct { unsigned char addr; char index[8]; char type[24]; } g_u[MAX_U];
static struct { char type[24]; char name[72]; } g_n[MAX_N];
static int g_nu, g_nn;
static unsigned char g_ask[256];   /* addresses to ask */
static char g_own_name[256][40];   /* dtc-own.txt's "A <addr>|<name>" */

static void load_types(void)
{
    char line[256];
    unsigned i;
    FILE *f = fopen(OWN_FILE, "r");
    for (i = 0; i < sizeof(kUnits) / sizeof(kUnits[0]); ++i) g_ask[kUnits[i].addr] = 1;
    while (f && fgets(line, sizeof(line), f)) {
        unsigned a;
        char *bar = strchr(line, '|');
        if (line[0] != 'A' || !bar || sscanf(line, "A %2x", &a) != 1) continue;
        bar[1 + strcspn(bar + 1, "\r\n")] = 0;
        snprintf(g_own_name[a & 0xFF], sizeof(g_own_name[0]), "%s", bar + 1);
        g_ask[a & 0xFF] = 1;
    }
    if (f) fclose(f);
    f = fopen(TEXTS_FILE, "r");
    if (!f) return;
    while (fgets(line, sizeof(line), f) && line[0] != 'C') {
        unsigned a;
        line[strcspn(line, "\r\n")] = 0;
        if (line[0] == 'U' && g_nu < MAX_U &&
            sscanf(line, "U %2x %7s %23s", &a, g_u[g_nu].index, g_u[g_nu].type) == 3) {
            g_u[g_nu].addr = (unsigned char)a;
            g_ask[a & 0xFF] = 1;
            ++g_nu;
        } else if (line[0] == 'N' && g_nn < MAX_N) {
            char *bar = strchr(line, '|');
            if (!bar) continue;
            *bar = 0;
            snprintf(g_n[g_nn].type, sizeof(g_n[0].type), "%s", line + 2);
            snprintf(g_n[g_nn].name, sizeof(g_n[0].name), "%s", bar + 1);
            ++g_nn;
        }
    }
    fclose(f);
}

/* the unit's ECU type: exact index, else the same index but the last digit (0F1190 / 0F1198), else the address's only type */
static const char *find_type(unsigned char addr, const char *index)
{
    const char *family = 0, *only = 0;
    int i, several = 0;
    for (i = 0; i < g_nu; ++i) {
        if (g_u[i].addr != addr) continue;
        if (index[0] && !strcmp(g_u[i].index, index)) return g_u[i].type;
        if (index[0] && !family && !strncmp(g_u[i].index, index, 5)) family = g_u[i].type;
        if (only && strcmp(only, g_u[i].type)) several = 1;
        if (!only) only = g_u[i].type;
    }
    return family ? family : several ? 0 : only;
}

static const char *type_name(const char *type)
{
    int i;
    for (i = 0; type && i < g_nn; ++i)
        if (!strcmp(g_n[i].type, type)) return g_n[i].name;
    return 0;
}

static const char *unit_name(unsigned char addr)
{
    unsigned i;
    if (g_own_name[addr][0]) return g_own_name[addr];
    for (i = 0; i < sizeof(kUnits) / sizeof(kUnits[0]); ++i)
        if (kUnits[i].addr == addr && kUnits[i].name[0]) return kUnits[i].name;
    return 0;
}

#define MAX_CODES 160
static struct { unsigned char addr, status; char code[8]; const char *type, *guess; char text[160]; } g_codes[MAX_CODES];
static int g_ncodes;

/* one pass over the "C <type> <code>|<text>" lines for every code read */
static void find_texts(void)
{
    static char line[512];
    FILE *f;
    if (!g_ncodes || !(f = fopen(TEXTS_FILE, "r"))) return;
    while (fgets(line, sizeof(line), f)) {
        char *sp, *bar;
        int i;
        if (line[0] != 'C' || !(sp = strchr(line + 2, ' ')) || !(bar = strchr(sp, '|'))) continue;
        *sp = 0;
        *bar = 0;
        for (i = 0; i < g_ncodes; ++i) {
            int u;
            if (g_codes[i].text[0] || strcmp(g_codes[i].code, sp + 1)) continue;
            if (g_codes[i].type) {
                if (strcmp(g_codes[i].type, line + 2)) continue;
            } else {   /* unknown index: the first of the address's types that has the code */
                for (u = 0; u < g_nu && !(g_u[u].addr == g_codes[i].addr && !strcmp(g_u[u].type, line + 2)); ++u) {}
                if (u == g_nu) continue;
                g_codes[i].guess = g_u[u].type;
            }
            bar[1 + strcspn(bar + 1, "\r\n")] = 0;
            snprintf(g_codes[i].text, sizeof(g_codes[i].text), "%s", bar + 1);
        }
    }
    fclose(f);
}

/* codes still without text: dtc-own.txt's "C <addr>[,<addr>] <code>|<text>" */
static void find_own_texts(void)
{
    char line[256];
    FILE *f;
    if (!g_ncodes || !(f = fopen(OWN_FILE, "r"))) return;
    while (fgets(line, sizeof(line), f)) {
        char addrs[32], code[8], *bar = strchr(line, '|');
        int i;
        if (line[0] != 'C' || !bar || sscanf(line, "C %31s %6[0-9A-F]", addrs, code) != 2) continue;
        bar[1 + strcspn(bar + 1, "\r\n")] = 0;
        for (i = 0; i < g_ncodes; ++i) {
            char *a;
            if (g_codes[i].text[0] || strcmp(g_codes[i].code, code)) continue;
            for (a = addrs; *a; a += strcspn(a, ","), a += *a == ',') {
                unsigned v;
                if (sscanf(a, "%2x", &v) == 1 && v == g_codes[i].addr) {
                    snprintf(g_codes[i].text, sizeof(g_codes[i].text), "%s", bar + 1);
                    break;
                }
            }
        }
    }
    fclose(f);
}

/* every unit's codes into g_lines, one line per code */
/* Without the gateway: the engine computers through the MOST diagnostic tunnel (nbt_knob --diag; iDriveDeck reaches the
 * DME that way with nothing in the OBD port). clear: 14 FF FF FF first. Returns the units that answered. */
static int tunnel_read(int clear)
{
    static const unsigned char dmes[2] = {0x12, 0x13};
    char cmd[400], line[1200];
    int units = 0;
    unsigned i;
    FILE *p;
    snprintf(cmd, sizeof(cmd), "LD_LIBRARY_PATH=/opt/sys/lib:/lib:/usr/lib /var/opt/hmi/data/rw/NbtAndroidAutoRT/nbt_knob "
             "%s --diag 12,22F150 --diag 12,19020C --diag 13,22F150 --diag 13,19020C 2>/dev/null",
             clear ? "--diag 12,14FFFFFF --diag 13,14FFFFFF" : "");
    if (!(p = popen(cmd, "r"))) return 0;
    {
        char index[2][8] = {"", ""};
        while (fgets(line, sizeof(line), p)) {
            unsigned ecu;
            char hex[1100];
            size_t n, k;
            if (sscanf(line, "DIAG %x %1099s", &ecu, hex) != 2 || !strcmp(hex, "NONE")) continue;
            n = strlen(hex);
            for (i = 0; i < 2 && dmes[i] != ecu; ++i) {}
            if (i == 2) continue;
            if (!strncmp(hex, "62F150", 6) && n >= 12) { memcpy(index[i], hex + 6, 6); index[i][6] = 0; continue; }
            if (strncmp(hex, "5902", 4)) continue;   /* 54 (cleared) or a refusal */
            ++units;
            for (k = 6; k + 8 <= n && g_ncodes < MAX_CODES; k += 8) {   /* 59 02 mask, then code (3) + status (1) */
                unsigned st;
                memcpy(g_codes[g_ncodes].code, hex + k, 6);
                g_codes[g_ncodes].code[6] = 0;
                sscanf(hex + k + 6, "%2x", &st);
                g_codes[g_ncodes].addr = (unsigned char)ecu;
                g_codes[g_ncodes].status = (unsigned char)st;
                g_codes[g_ncodes].type = find_type((unsigned char)ecu, index[i]);
                g_codes[g_ncodes].guess = 0;
                g_codes[g_ncodes].text[0] = 0;
                ++g_ncodes;
            }
        }
    }
    pclose(p);
    return units;
}

/* every unit's codes into g_lines, one line per code */
static int read_all(int s, int *units_out, int tunnel)
{
    static const unsigned char req[3] = {0x19, 0x02, 0x0C}, sgbd[3] = {0x22, 0xF1, 0x50};
    unsigned char r[1024];
    unsigned a;
    int units = 0, i;
    for (a = 0; a < 256; ++a) {
        int n, k;
        char index[8] = "";
        const char *type;
        if (!g_ask[a]) continue;
        n = uds(s, (unsigned char)a, req, 3, r, sizeof(r));
        if (n < 3 || r[0] != 0x59) continue;
        ++units;
        if (n > 3) {   /* only units with codes: their type */
            unsigned char id[64];
            int m = uds(s, (unsigned char)a, sgbd, 3, id, sizeof(id));
            if (m >= 6 && id[0] == 0x62) snprintf(index, sizeof(index), "%02X%02X%02X", id[3], id[4], id[5]);
        }
        type = find_type((unsigned char)a, index);
        for (k = 3; k + 4 <= n && g_ncodes < MAX_CODES; k += 4) {   /* 3 bytes code, 1 byte status */
            g_codes[g_ncodes].addr = (unsigned char)a;
            g_codes[g_ncodes].status = r[k + 3];
            snprintf(g_codes[g_ncodes].code, sizeof(g_codes[0].code), "%02X%02X%02X", r[k], r[k + 1], r[k + 2]);
            g_codes[g_ncodes].type = type;
            g_codes[g_ncodes].guess = 0;
            g_codes[g_ncodes].text[0] = 0;
            ++g_ncodes;
        }
    }
    if (tunnel) units += tunnel_read(0);
    find_texts();
    find_own_texts();
    for (i = 0; i < g_ncodes && g_used + 600 < sizeof(g_lines); ++i) {
        const char *type = g_codes[i].type ? g_codes[i].type : g_codes[i].guess, *name = type_name(type),
                   *shortname = unit_name(g_codes[i].addr);
        const char *text = g_codes[i].text[0] ? g_codes[i].text : "(no text)";
        g_used += (size_t)snprintf(g_lines + g_used, sizeof(g_lines) - g_used,
                                   "%s: %s %s\t%s / %s / Module: %s%s%s%s\n",
                                   shortname ? shortname : name ? name : "Unit", g_codes[i].code, text,
                                   (g_codes[i].status & 1) ? "Present now" : "Not present now, stored", text,
                                   name ? name : shortname ? shortname : "unknown",
                                   type ? " (" : "", type ? type : "", !type ? "" : g_codes[i].type ? ")" : "?)");
    }
    *units_out = units;
    return g_ncodes;
}

int main(int argc, char **argv)
{
    char used[96];
    int s, units = 0, codes;
    const int clear = argc > 1 && !strcmp(argv[1], "clear");
    if (argc < 2 || (!clear && strcmp(argv[1], "read"))) {
        fprintf(stderr, "usage: nbt_dtc read|clear [ip]\n");
        return 1;
    }
    s = open_port(argc > 2 ? argv[2] : 0, used, sizeof(used));
    if (s < 0) { printf("No diagnostic port reachable\n"); return 2; }
    printf("Via %s\n", used);
    fflush(stdout);
    load_types();
    if (clear) {
        static const unsigned char req[4] = {0x14, 0xFF, 0xFF, 0xFF};
        unsigned char r[64];
        unsigned a;
        int ok = 0, tried = 0;
        g_first_ms = 1500;   /* clearing may take a unit longer */
        for (a = 0; a < 256; ++a) {
            int n = g_ask[a] ? uds(s, (unsigned char)a, req, 4, r, sizeof(r)) : 0;
            if (n <= 0) continue;
            ++tried;
            if (r[0] == 0x54) ++ok;
            else printf("%s: not cleared (7F %02X)\n", unit_name((unsigned char)a) ? unit_name((unsigned char)a) : "Unit",
                        n >= 3 ? r[2] : 0);
        }
        printf("Cleared %d of %d units\n", ok, tried);
        g_first_ms = 500;
    }
    {
        const int tunnel = !strncmp(used, "head unit only", 14);
        if (clear && tunnel) { tunnel_read(1); g_ncodes = 0; printf("Engine computers: clear sent through MOST\n"); }
        codes = read_all(s, &units, tunnel);
        if (tunnel) printf("Engine computers (12, 13) read through MOST, others need the gateway\n");
    }
    printf("%d fault codes in %d units%s\n%s", codes, units, clear ? " (still stored)" : "", g_lines);
    close(s);
    return 0;
}
