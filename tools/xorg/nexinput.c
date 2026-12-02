/* Nex input driver for kdrive: one /dev/events stream (struct {u32 type, code; s32 value}, Linux KEY_/BTN_/REL_ codes)
   feeds both the keyboard and the pointer. Included from linux.c. */
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>

struct nex_ev { uint32_t type, code; int32_t value; };
static KdKeyboardInfo *nex_ki;
static KdPointerInfo *nex_pi;
static int nex_fd = -1;

static void
NexRead(int fd, void *closure)
{
    struct nex_ev ev[64];
    int i, n = read(fd, ev, sizeof(ev));

    (void) closure;
    if (n <= 0)
        return;
    n /= sizeof(struct nex_ev);
    for (i = 0; i < n; i++) {
        if (ev[i].type == 2 && nex_pi) {                 /* EV_REL */
            int flags = KD_MOUSE_DELTA | nex_pi->buttonState;

            if (ev[i].code == 0)
                KdEnqueuePointerEvent(nex_pi, flags, ev[i].value, 0, 0);
            else if (ev[i].code == 1)
                KdEnqueuePointerEvent(nex_pi, flags, 0, ev[i].value, 0);
            else if (ev[i].code == 8 && ev[i].value) {   /* REL_WHEEL */
                int k, cnt = ev[i].value < 0 ? -ev[i].value : ev[i].value;
                unsigned long b = ev[i].value > 0 ? KD_BUTTON_4 : KD_BUTTON_5;

                for (k = 0; k < cnt; k++) {
                    KdEnqueuePointerEvent(nex_pi, flags | b, 0, 0, 0);
                    KdEnqueuePointerEvent(nex_pi, flags, 0, 0, 0);
                }
            }
        }
        else if (ev[i].type == 1) {                      /* EV_KEY */
            if (ev[i].code >= 0x110 && ev[i].code <= 0x112) {
                if (nex_pi) {
                    int flags = KD_MOUSE_DELTA | nex_pi->buttonState;
                    unsigned long b = ev[i].code == 0x110 ? KD_BUTTON_1 :
                                      ev[i].code == 0x112 ? KD_BUTTON_2 : KD_BUTTON_3;

                    if (ev[i].value) flags |= b; else flags &= ~b;
                    KdEnqueuePointerEvent(nex_pi, flags, 0, 0, 0);
                }
            }
            else if (ev[i].code < 248 && ev[i].value != 2 && nex_ki)
                KdEnqueueKeyboardEvent(nex_ki, ev[i].code, !ev[i].value);
        }
    }
}

static Bool
NexOpen(void)
{
    if (nex_fd >= 0)
        return TRUE;
    nex_fd = open("/dev/events", O_RDONLY);
    if (nex_fd < 0) {
        ErrorF("nex input: cannot open /dev/events\n");
        return FALSE;
    }
    ioctl(nex_fd, 0x4501, 0);                            /* flush queue */
    if (!KdRegisterFd(nex_fd, NexRead, &nex_fd)) {
        close(nex_fd);
        nex_fd = -1;
        return FALSE;
    }
    return TRUE;
}

static void
NexClose(void)
{
    if (nex_fd >= 0 && !nex_ki && !nex_pi) {
        KdUnregisterFd(&nex_fd, nex_fd, TRUE);
        nex_fd = -1;
    }
}

static Status
NexKbdInit(KdKeyboardInfo * ki)
{
    ki->minScanCode = 0;
    ki->maxScanCode = 247;
    if (!ki->name)
        ki->name = strdup("Nex keyboard");
    return Success;
}

static Status
NexKbdEnable(KdKeyboardInfo * ki)
{
    if (!NexOpen())
        return BadMatch;
    nex_ki = ki;
    return Success;
}

static void NexKbdLeds(KdKeyboardInfo * ki, int leds) { (void) ki; (void) leds; }
static void NexKbdBell(KdKeyboardInfo * ki, int v, int p, int d) { (void) ki; (void) v; (void) p; (void) d; }
static void NexKbdDisable(KdKeyboardInfo * ki) { if (nex_ki == ki) nex_ki = NULL; NexClose(); }
static void NexKbdFini(KdKeyboardInfo * ki) { (void) ki; }

KdKeyboardDriver NexKeyboardDriver = {
    .name = "nex", .Init = NexKbdInit, .Enable = NexKbdEnable, .Leds = NexKbdLeds,
    .Bell = NexKbdBell, .Disable = NexKbdDisable, .Fini = NexKbdFini,
};

static Status
NexPtrInit(KdPointerInfo * pi)
{
    pi->nAxes = 2;
    pi->nButtons = 5;
    if (!pi->name)
        pi->name = strdup("Nex pointer");
    return Success;
}

static Status
NexPtrEnable(KdPointerInfo * pi)
{
    if (!NexOpen())
        return BadMatch;
    nex_pi = pi;
    return Success;
}

static void NexPtrDisable(KdPointerInfo * pi) { if (nex_pi == pi) nex_pi = NULL; NexClose(); }
static void NexPtrFini(KdPointerInfo * pi) { (void) pi; }

KdPointerDriver NexPointerDriver = {
    .name = "nex", .Init = NexPtrInit, .Enable = NexPtrEnable,
    .Disable = NexPtrDisable, .Fini = NexPtrFini,
};
