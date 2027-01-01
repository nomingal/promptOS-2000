/* Polled xHCI driver with USB HID boot keyboard and mouse. No hubs. */
#include <stdint.h>
#include "usb.h"
#include "ports.h"
#include "graphics.h"
#include "rtc.h"
#include "mouse.h"
#include "keyboard.h"

typedef struct { uint32_t p, ph, st, ctl; } trb_t;
typedef struct { trb_t* t; int i, cycle; } ring_t;
typedef struct {
    volatile uint8_t *op, *rt; volatile uint32_t* db;
    ring_t cmd; trb_t* ev; int ev_i, ev_c, csz, ports;
    uint64_t* dcbaa;
    uint8_t port_slot[256], *mem[33];   /* hot plug: slot per port, pages per slot */
} hc_t;
typedef struct { hc_t* h; int slot, dci, mouse, len, port; ring_t r; uint8_t *buf, last[8]; } hid_t;

/* mass storage (bulk-only transport) */
typedef struct { hc_t* h; int slot, port, dci_in, dci_out; uint8_t ep_in, ep_out; ring_t in, out, ep0; uint8_t *buf; uint32_t sectors, tag; } msc_t;
static msc_t mscs[4];
static int nmsc;

static uint8_t pool[2 * 1024 * 1024] __attribute__((aligned(4096)));
static uint32_t pool_used;
static hc_t hcs[3];
static hid_t hids[8];
static int nhc, nhid;
static uint8_t rep_key, rep_ext;
static uint32_t rep_at;
char usb_log[10][48];
int usb_log_lines;

static void* alloc(int pages) {          /* zeroed, page aligned, identity mapped */
    if (pool_used + pages * 4096u > sizeof pool) return 0;
    void* p = pool + pool_used;
    pool_used += pages * 4096u;
    return p;
}
static void logf2(const char* s, uint32_t a, uint32_t b) {  /* '#' = hex of a, then b */
    if (usb_log_lines >= 10) return;
    char* o = usb_log[usb_log_lines++];
    int n = 0, used = 0;
    for (; *s && n < 38; s++) {
        if (*s != '#') { o[n++] = *s; continue; }
        uint32_t v = used++ ? b : a;
        int shift = 28;
        while (shift && !(v >> shift)) shift -= 4;
        for (; shift >= 0; shift -= 4) o[n++] = "0123456789ABCDEF"[(v >> shift) & 15];
    }
    o[n] = 0;
}
static uint32_t rd(volatile uint8_t* b, uint32_t o) { return *(volatile uint32_t*)(b + o); }
static void wr(volatile uint8_t* b, uint32_t o, uint32_t v) { *(volatile uint32_t*)(b + o) = v; }
static void wr64(volatile uint8_t* b, uint32_t o, const void* p) { wr(b, o, (uint32_t)p); wr(b, o + 4, 0); }
static void delay(uint32_t ticks) { uint32_t end = timer_get_ticks() + ticks + 1; while (timer_get_ticks() < end) __asm__ volatile("pause"); }
static int wait(volatile uint8_t* b, uint32_t o, uint32_t mask, uint32_t want) {
    for (int i = 0; i < 100; i++) { if ((rd(b, o) & mask) == want) return 1; delay(0); }
    return 0;
}

static int ring_new(ring_t* r) { r->t = alloc(1); r->i = 0; r->cycle = 1; return r->t != 0; }
static void push(ring_t* r, uint32_t p, uint32_t st, uint32_t ctl) {
    trb_t* t = &r->t[r->i];
    t->p = p; t->ph = 0; t->st = st;
    __asm__ volatile("" ::: "memory");
    t->ctl = ctl | r->cycle;
    if (++r->i == 255) {                 /* link back to the start, toggle cycle */
        r->t[255].p = (uint32_t)r->t; r->t[255].ph = 0; r->t[255].st = 0;
        r->t[255].ctl = (6 << 10) | 2 | r->cycle;
        r->i = 0; r->cycle ^= 1;
    }
}

static void feed(uint8_t code, uint8_t ext, int down) {
    if (ext) keyboard_scancode(0xE0);
    keyboard_scancode(down ? code : code | 0x80);
}
/* HID usage -> PS/2 set 1 scancode (0x100 = E0 prefix) */
static uint16_t to_ps2(uint8_t u) {
    static const uint8_t a[] = {
        0x1E,0x30,0x2E,0x20,0x12,0x21,0x22,0x23,0x17,0x24,0x25,0x26,0x32,0x31,0x18,0x19,0x10,0x13,0x1F,0x14,0x16,0x2F,0x11,0x2D,0x15,0x2C,
        2,3,4,5,6,7,8,9,10,11, 0x1C,1,0x0E,0x0F,0x39,0x0C,0x0D,0x1A,0x1B,0x2B,0x2B,0x27,0x28,0x29,0x33,0x34,0x35,0x3A,
        0x3B,0x3C,0x3D,0x3E,0x3F,0x40,0x41,0x42,0x43,0x44,0x57,0x58};
    static const uint16_t nav[] = {0x152,0x147,0x149,0x153,0x14F,0x151,0x14D,0x14B,0x150,0x148,
        0, 0x135,0x37,0x4A,0x4E,0x11C,0x4F,0x50,0x51,0x4B,0x4C,0x4D,0x47,0x48,0x49,0x52,0x53};
    if (u >= 4 && u <= 0x45) return a[u - 4];
    if (u >= 0x49 && u <= 0x63) return nav[u - 0x49];
    return 0;
}
static int has(const uint8_t* r, uint8_t k) { for (int i = 2; i < 8; i++) if (r[i] == k) return 1; return 0; }

static void report(hid_t* d) {
    uint8_t* r = d->buf;
    if (d->mouse) {
        int x = mouse_x + (int8_t)r[1], y = mouse_y + (int8_t)r[2];
        mouse_x = x < 0 ? 0 : x >= (int)screen_w ? (int)screen_w - 1 : x;
        mouse_y = y < 0 ? 0 : y >= (int)screen_h ? (int)screen_h - 1 : y;
        mouse_buttons = r[0] & 7;
        ui_dirty = 1;
        return;
    }
    static const uint16_t mods[8] = {0x1D,0x2A,0x38,0x15B,0x11D,0x36,0x138,0x15C};
    for (int i = 0; i < 8; i++)
        if ((r[0] ^ d->last[0]) & (1 << i)) feed(mods[i], mods[i] >> 8, r[0] & (1 << i));
    if (r[2] == 1) return;               /* too many keys held */
    for (int i = 2; i < 8; i++) {
        uint8_t old = d->last[i], now = r[i];
        uint16_t c;
        if (old && !has(r, old) && (c = to_ps2(old))) { feed(c, c >> 8, 0); if ((uint8_t)c == rep_key) rep_key = 0; }
        if (now && !has(d->last, now) && (c = to_ps2(now))) {
            feed(c, c >> 8, 1);
            if (now != 0x39 && now != 0x41) { rep_key = c; rep_ext = c >> 8; rep_at = timer_get_ticks() + 50; }
        }
    }
    for (int i = 0; i < 8; i++) d->last[i] = r[i];
}

static void queue_in(hid_t* d) {
    push(&d->r, (uint32_t)d->buf, d->len, (1 << 10) | (1 << 5) | (1 << 2));
    d->h->db[d->slot] = d->dci;
}

/* take one event; HID reports are handled here. 0 = ring empty */
static int event(hc_t* h, trb_t* out) {
    trb_t* t = &h->ev[h->ev_i];
    if ((int)(t->ctl & 1) != h->ev_c) return 0;
    *out = *t;
    if (++h->ev_i == 256) { h->ev_i = 0; h->ev_c ^= 1; }
    wr64(h->rt, 0x38, &h->ev[h->ev_i]);
    wr(h->rt, 0x38, (uint32_t)&h->ev[h->ev_i] | 8);
    if (((out->ctl >> 10) & 63) == 32)
        for (int i = 0; i < nhid; i++) {
            hid_t* d = &hids[i];
            if (d->h != h || d->slot != (int)(out->ctl >> 24) || d->dci != (int)((out->ctl >> 16) & 31)) continue;
            int cc = out->st >> 24;
            if (cc == 1 || cc == 13) { report(d); queue_in(d); }
            out->ctl = 0;
        }
    return 1;
}
static int wait_event(hc_t* h, int type, trb_t* e) {
    uint32_t end = timer_get_ticks() + 100;
    while (timer_get_ticks() < end)
        if (event(h, e) && (int)((e->ctl >> 10) & 63) == type) return e->st >> 24;
    return 0;
}
static int command(hc_t* h, const void* ctx, uint32_t ctl, int* slot) {
    trb_t e;
    push(&h->cmd, (uint32_t)ctx, 0, ctl);
    h->db[0] = 0;
    int cc = wait_event(h, 33, &e);
    if (slot) *slot = e.ctl >> 24;
    return cc;
}
static int control(hc_t* h, int slot, ring_t* r, uint8_t type, uint8_t req, uint16_t val, uint16_t idx, uint16_t len, void* buf) {
    trb_t e;
    int in = type & 0x80;
    push(r, type | (req << 8) | ((uint32_t)val << 16), 8, (2 << 10) | (1 << 6) | (len ? (in ? 3u : 2u) << 16 : 0));
    r->t[r->i ? r->i - 1 : 254].ph = idx | ((uint32_t)len << 16);
    if (len) push(r, (uint32_t)buf, len, (3 << 10) | (in ? 1 << 16 : 0));
    push(r, 0, 0, (4 << 10) | (1 << 5) | (len && in ? 0 : 1 << 16));
    h->db[slot] = 1;
    int cc = wait_event(h, 32, &e);
    return cc == 1 || cc == 13;
}

/* one bulk transfer; returns the completion code (1 ok, 13 short, 6 stall) */
static int bulk(msc_t* m, int in, void* buf, uint32_t len) {
    trb_t e;
    int dci = in ? m->dci_in : m->dci_out;
    push(in ? &m->in : &m->out, (uint32_t)buf, len, (1 << 10) | (1 << 5) | (1 << 2));
    m->h->db[m->slot] = dci;
    uint32_t end = timer_get_ticks() + 500;
    while (timer_get_ticks() < end)
        if (event(m->h, &e) && ((e.ctl >> 10) & 63) == 32 &&
            (int)(e.ctl >> 24) == m->slot && (int)((e.ctl >> 16) & 31) == dci)
            return e.st >> 24;
    return 0;
}
static void unstall(msc_t* m, int in) {
    int dci = in ? m->dci_in : m->dci_out;
    ring_t* r = in ? &m->in : &m->out;
    command(m->h, 0, (14 << 10) | (m->slot << 24) | (dci << 16), 0);                          /* reset endpoint */
    command(m->h, (void*)((uint32_t)&r->t[r->i] | r->cycle), (16 << 10) | (m->slot << 24) | (dci << 16), 0);
    control(m->h, m->slot, &m->ep0, 0x02, 1, 0, in ? m->ep_in : m->ep_out, 0, 0);            /* clear halt */
}
/* SCSI command with data-in into m->buf + 4096. 1 = success */
static int scsi(msc_t* m, const uint8_t* cdb, int cdb_len, uint32_t len) {
    uint8_t *c = m->buf, *data = m->buf + 4096, *s = m->buf + 64;
    for (int i = 0; i < 31; i++) c[i] = 0;
    *(uint32_t*)c = 0x43425355;
    *(uint32_t*)(c + 4) = ++m->tag;
    *(uint32_t*)(c + 8) = len;
    c[12] = 0x80;
    c[14] = cdb_len;
    for (int i = 0; i < cdb_len; i++) c[15 + i] = cdb[i];
    if (bulk(m, 0, c, 31) != 1) return 0;
    if (len) {
        int cc = bulk(m, 1, data, len);
        if (cc == 6) unstall(m, 1);
        else if (cc != 1 && cc != 13) return 0;
    }
    for (int i = 0; i < 13; i++) s[i] = 0xFF;
    int cc = bulk(m, 1, s, 13);
    if (cc == 6) { unstall(m, 1); cc = bulk(m, 1, s, 13); }
    return (cc == 1 || cc == 13) && *(uint32_t*)s == 0x53425355 && s[12] == 0;
}
static int msc_ready(msc_t* m) {
    static const uint8_t test[6] = {0x00}, sense[6] = {0x03, 0, 0, 0, 18}, cap[10] = {0x25};
    uint8_t* d = m->buf + 4096;
    for (int i = 0; i < 40; i++) {                   /* sticks may need a few seconds */
        if (scsi(m, test, 6, 0) && scsi(m, cap, 10, 8)) {
            uint32_t last = ((uint32_t)d[0] << 24) | (d[1] << 16) | (d[2] << 8) | d[3];
            uint32_t size = ((uint32_t)d[4] << 24) | (d[5] << 16) | (d[6] << 8) | d[7];
            if (size != 512) return 0;
            m->sectors = last == 0xFFFFFFFF ? last : last + 1;
            return 1;
        }
        scsi(m, sense, 6, 18);
        delay(10);
    }
    return 0;
}
int usb_disk_count(void) { return nmsc; }
uint32_t usb_disk_sectors(int unit) { return mscs[unit].sectors; }
int usb_disk_read(int unit, uint32_t lba, uint32_t count, void* out) {
    if (unit < 0 || unit >= nmsc || !mscs[unit].h) return -1;
    msc_t* m = &mscs[unit];
    uint8_t* o = out;
    while (count) {
        uint32_t n = count > 8 ? 8 : count;
        uint8_t cdb[10] = {0x28, 0, lba >> 24, lba >> 16, lba >> 8, lba, 0, 0, n, 0};
        if (!scsi(m, cdb, 10, n * 512) && !scsi(m, cdb, 10, n * 512)) return -1;
        for (uint32_t i = 0; i < n * 512; i++) o[i] = m->buf[4096 + i];
        o += n * 512; lba += n; count -= n;
    }
    return 0;
}

static void enumerate(hc_t* h, int port, int speed) {
    int slot, cs = h->csz;
    if (command(h, 0, 9 << 10, &slot) != 1 || slot > 32) { logf2("p#: enable slot failed", port, 0); return; }
    h->port_slot[port] = slot;
    if (!h->mem[slot] && !(h->mem[slot] = alloc(4))) return;
    uint8_t *m = h->mem[slot], *in = m + 4096, *out = m + 8192, *d = m + 12288;
    for (int i = 0; i < 4 * 4096; i++) m[i] = 0;
    ring_t ring = { (trb_t*)m, 0, 1 }, *ep0 = &ring;
    h->dcbaa[slot] = (uint32_t)out;

    uint32_t* ic = (uint32_t*)in;
    uint32_t *sc = (uint32_t*)(in + cs), *e0 = (uint32_t*)(in + 2 * cs);
    uint32_t mps = speed == 4 ? 512 : speed == 3 ? 64 : 8;
    ic[1] = 3;
    sc[0] = (speed << 20) | (1u << 27);
    sc[1] = port << 16;
    e0[1] = (3 << 1) | (4 << 3) | (mps << 16);
    e0[2] = (uint32_t)ep0->t | 1;
    e0[4] = 8;
    int cc = command(h, in, (11 << 10) | (slot << 24), 0);
    if (cc != 1) { logf2("p#: address failed cc=#", port, cc); return; }
    delay(1);
    if (!control(h, slot, ep0, 0x80, 6, 0x100, 0, 8, d)) { logf2("p#: no descriptor", port, 0); return; }
    if (speed == 1 && d[7] != 8) {
        ic[1] = 2;
        e0[1] = (3 << 1) | (4 << 3) | ((uint32_t)d[7] << 16);
        command(h, in, (13 << 10) | (slot << 24), 0);
    }
    if (!control(h, slot, ep0, 0x80, 6, 0x200, 0, 9, d)) return;
    int total = d[2] | (d[3] << 8), cfg = d[5];
    if (total > 1024) total = 1024;
    if (!control(h, slot, ep0, 0x80, 6, 0x200, 0, total, d)) return;

    {
        int is_msc = 0, ei = -1, eo = -1;             /* descriptor offsets of the bulk endpoints */
        for (int i = 0; i + 2 <= total && d[i]; i += d[i]) {
            if (d[i + 1] == 4) is_msc = d[i + 5] == 8 && d[i + 6] == 6 && d[i + 7] == 0x50;
            if (d[i + 1] != 5 || !is_msc || (d[i + 3] & 3) != 2) continue;
            if (d[i + 2] & 0x80) { if (ei < 0) ei = i; } else if (eo < 0) eo = i;
        }
        if (ei >= 0 && eo >= 0 && nmsc < 4) {
            msc_t* k = &mscs[nmsc];
            uint8_t* mem = alloc(4);          /* command page, data page, two rings */
            if (!mem) return;
            k->h = h; k->slot = slot; k->port = port; k->buf = mem;
            k->in = (ring_t){ (trb_t*)(mem + 2 * 4096), 0, 1 };
            k->out = (ring_t){ (trb_t*)(mem + 3 * 4096), 0, 1 };
            uint32_t add_ep = 1;
            int top = 0;
            for (int j = 0; j < 2; j++) {
                int i = j ? eo : ei;
                int dci = (d[i + 2] & 15) * 2 + (j ? 0 : 1);
                uint32_t size = (d[i + 4] | (d[i + 5] << 8)) & 0x7FF;
                int next = i + d[i], burst = (next + 3 <= total && d[next + 1] == 0x30) ? d[next + 2] : 0;
                uint32_t* ep = (uint32_t*)(in + (dci + 1) * cs);
                ep[1] = (3 << 1) | ((j ? 2u : 6u) << 3) | (burst << 8) | (size << 16);
                ep[2] = (uint32_t)(j ? k->out.t : k->in.t) | 1;
                ep[4] = 3072;
                if (j) { k->dci_out = dci; k->ep_out = d[i + 2]; }
                else { k->dci_in = dci; k->ep_in = d[i + 2]; }
                add_ep |= 1u << dci;
                if (dci > top) top = dci;
            }
            ic[1] = add_ep;
            sc[0] = (speed << 20) | ((uint32_t)top << 27);
            cc = command(h, in, (12 << 10) | (slot << 24), 0);
            if (cc != 1 || !control(h, slot, ep0, 0, 9, cfg, 0, 0, 0)) { logf2("p#: disk configure failed cc=#", port, cc); return; }
            k->ep0 = *ep0;
            if (!msc_ready(k)) { logf2("p#: USB disk not ready", port, 0); return; }
            nmsc++;
            logf2("p#: USB disk OK (# sectors)", port, k->sectors);
            return;
        }
    }

    int found[8], nf = 0, proto = 0, iface = 0, ifaces[8], max_dci = 1;
    uint32_t add = 1;
    for (int i = 0; i + 2 <= total && d[i]; i += d[i]) {
        if (d[i + 1] == 4) { iface = d[i + 2]; proto = (d[i + 5] == 3 && d[i + 6] == 1) ? d[i + 7] : 0; }
        if (d[i + 1] != 5 || !proto || !(d[i + 2] & 0x80) || (d[i + 3] & 3) != 3) continue;
        int n = 0;
        while (n < 8 && hids[n].h) n++;
        if (n == 8 || nf == 8) break;
        hid_t* k = &hids[n];
        int dci = (d[i + 2] & 15) * 2 + 1, size = (d[i + 4] | (d[i + 5] << 8)) & 0x7FF, iv = d[i + 6];
        if (speed <= 2) { int l = 3; while ((1 << (l - 2)) <= iv && l < 10) l++; iv = l; }
        else iv = iv ? iv - 1 : 0;
        if (!k->buf && !(k->buf = alloc(2))) break;
        for (int j = 0; j < 2 * 4096; j++) k->buf[j] = 0;
        k->r = (ring_t){ (trb_t*)(k->buf + 4096), 0, 1 };
        for (int j = 0; j < 8; j++) k->last[j] = 0;
        k->port = port;
        k->h = h; k->slot = slot; k->dci = dci; k->mouse = proto == 2; k->len = size > 64 ? 64 : size;
        uint32_t* ep = (uint32_t*)(in + (dci + 1) * cs);
        ep[0] = iv << 16;
        ep[1] = (3 << 1) | (7 << 3) | ((uint32_t)size << 16);
        ep[2] = (uint32_t)k->r.t | 1;
        ep[4] = k->len | ((uint32_t)size << 16);
        add |= 1u << dci;
        if (dci > max_dci) max_dci = dci;
        ifaces[nf] = iface;
        found[nf++] = n;
        if (n >= nhid) nhid = n + 1;
        proto = 0;
    }
    if (!nf) { logf2("p#: not a keyboard/mouse (speed #)", port, speed); return; }
    ic[1] = add;
    sc[0] = (speed << 20) | ((uint32_t)max_dci << 27);
    cc = command(h, in, (12 << 10) | (slot << 24), 0);
    if (cc != 1 || !control(h, slot, ep0, 0, 9, cfg, 0, 0, 0)) { logf2("p#: configure failed cc=#", port, cc); for (int i = 0; i < nf; i++) hids[found[i]].h = 0; return; }
    for (int j = 0; j < nf; j++) {
        int i = found[j];
        control(h, slot, ep0, 0x21, 0x0B, 0, ifaces[j], 0, 0);   /* boot protocol */
        control(h, slot, ep0, 0x21, 0x0A, 0, ifaces[j], 0, 0);   /* report on change */
        queue_in(&hids[i]);
        logf2(hids[i].mouse ? "p#: USB mouse OK" : "p#: USB keyboard OK", port, 0);
    }
}

static void port_update(hc_t* h, int port, int boot);

static void start(volatile uint8_t* base) {
    hc_t* h = &hcs[nhc];
    uint32_t p1 = rd(base, 4), p2 = rd(base, 8), cc1 = rd(base, 16);
    h->op = base + (rd(base, 0) & 0xFF);
    h->db = (volatile uint32_t*)(base + (rd(base, 0x14) & ~3u));
    h->rt = base + (rd(base, 0x18) & ~31u);
    h->csz = (cc1 & 4) ? 64 : 32;
    h->ports = p1 >> 24;

    for (uint32_t x = (cc1 >> 16) << 2, n = 0; x && x < 0x10000 && n < 32; n++) {   /* take over from firmware */
        uint32_t v = rd(base, x);
        if ((v & 0xFF) == 1) {
            wr(base, x, v | (1u << 24));
            wait(base, x, 1u << 16, 0);
            wr(base, x + 4, (rd(base, x + 4) & 0x000E1FEE) | 0xE0000000);
        }
        if (!((v >> 8) & 0xFF)) break;
        x += ((v >> 8) & 0xFF) << 2;
    }
    wr(h->op, 0, rd(h->op, 0) & ~1u);
    wait(h->op, 4, 1, 1);
    wr(h->op, 0, 2);                                        /* reset */
    delay(1);
    if (!wait(h->op, 0, 2, 0) || !wait(h->op, 4, 1u << 11, 0)) { logf2("xHCI reset failed", 0, 0); return; }

    int slots = p1 & 0xFF, scratch = (((p2 >> 21) & 31) << 5) | (p2 >> 27);
    if (slots > 32) slots = 32;
    wr(h->op, 0x38, slots);
    h->dcbaa = alloc(1);
    h->ev = alloc(1);
    uint32_t* erst = alloc(1);
    if (!h->dcbaa || !h->ev || !erst || !ring_new(&h->cmd)) return;
    if (scratch) {
        uint64_t* arr = alloc(2);
        if (!arr || scratch > 512) return;
        for (int i = 0; i < scratch; i++) if (!(arr[i] = (uint32_t)alloc(1))) { logf2("no memory: # scratch pages", scratch, 0); return; }
        h->dcbaa[0] = (uint32_t)arr;
    }
    wr64(h->op, 0x30, h->dcbaa);
    wr(h->op, 0x18, (uint32_t)h->cmd.t | 1); wr(h->op, 0x1C, 0);
    erst[0] = (uint32_t)h->ev; erst[2] = 256;
    h->ev_c = 1;
    wr(h->rt, 0x28, 1);
    wr64(h->rt, 0x38, h->ev);
    wr64(h->rt, 0x30, erst);
    wr(h->op, 0, 1);                                        /* run */
    nhc++;

    for (int i = 0; i < h->ports; i++) {                    /* power every port */
        uint32_t o = 0x400 + 16 * i, v = rd(h->op, o);
        if (!(v & (1 << 9))) wr(h->op, o, 1 << 9);
    }
    delay(30);
    for (int i = 0; i < h->ports; i++) port_update(h, i + 1, 1);
}

static void detach(hc_t* h, int port) {
    int slot = h->port_slot[port];
    if (!slot) return;
    for (int i = 0; i < nhid; i++) {
        hid_t* d = &hids[i];
        if (d->h != h || d->port != port) continue;
        for (int j = 0; j < 8; j++) d->buf[j] = 0;
        report(d);                       /* release held keys and buttons */
        d->h = 0;
    }
    for (int i = 0; i < nmsc; i++)
        if (mscs[i].h == h && mscs[i].port == port) mscs[i].h = 0;
    rep_key = 0;
    command(h, 0, (10 << 10) | (slot << 24), 0);   /* disable slot */
    h->dcbaa[slot] = 0;
    h->port_slot[port] = 0;
}

/* handle a plug or unplug on one root port */
static void port_update(hc_t* h, int port, int boot) {
    uint32_t o = 0x400 + 16 * (port - 1), v = rd(h->op, o);
    if (!boot && !(v & (1 << 17))) return;          /* no connect change */
    wr(h->op, o, (1 << 9) | (v & 0x00FE0000));      /* clear change bits */
    detach(h, port);
    if (!(v & 1)) return;
    delay(10);                                      /* let the plug settle */
    if (!(rd(h->op, o) & 1)) return;
    wr(h->op, o, (1 << 9) | (1 << 4));              /* port reset */
    wait(h->op, o, 1 << 21, 1 << 21);
    delay(3);
    v = rd(h->op, o);
    wr(h->op, o, (1 << 9) | (v & 0x00FC0000));      /* keep a new connect change */
    if (v & 2) enumerate(h, port, (v >> 10) & 15);
    else logf2("p#: port not enabled #", port, v);
}

static uint32_t pci(uint32_t addr) { outl(0xCF8, addr); return inl(0xCFC); }

void usb_init(void) {
    for (uint32_t bdf = 0; bdf < 0x10000 && nhc < 3; bdf++) {
        uint32_t a = 0x80000000u | (bdf << 8);
        if (pci(a) == 0xFFFFFFFF || (pci(a | 8) >> 8) != 0x0C0330) continue;
        uint64_t bar = pci(a | 0x10) & ~15u;
        if ((pci(a | 0x10) & 6) == 4) bar |= (uint64_t)pci(a | 0x14) << 32;
        uint32_t cmd = pci(a | 4);
        outl(0xCF8, a | 4); outl(0xCFC, (cmd & 0xFFFF) | 6);    /* memory + bus master */
        logf2("xHCI at PCI #", bdf, 0);
        start((volatile uint8_t*)map_mmio(bar, nhc));
    }
    if (!nhc) logf2("no xHCI controller", 0, 0);
}

void usb_poll(void) {
    trb_t e;
    for (int i = 0; i < nhc; i++) {
        uint8_t before = mouse_buttons;
        while (mouse_buttons == before && event(&hcs[i], &e)) {}
    }
    static uint32_t next_scan;
    if (timer_get_ticks() >= next_scan) {           /* hot plug, 4x per second */
        for (int i = 0; i < nhc; i++)
            for (int p = 1; p <= hcs[i].ports; p++) port_update(&hcs[i], p, 0);
        next_scan = timer_get_ticks() + 25;
    }
    if (rep_key && timer_get_ticks() >= rep_at) { feed(rep_key, rep_ext, 1); rep_at = timer_get_ticks() + 3; }
}
