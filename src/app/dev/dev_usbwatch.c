/* dev_usbwatch.h: the USB watch of gpSP r19's and PocketSNES's pad glue (PocketSNES f166d34 frontend/dev/
 * nspire_usbpad_glue.c, "g:N" below; gpSP 70e9ce2 DEVNOTES "Hub", "Hub 2", "Hub 3", "Hub 4", "Hub 5"), without the pad
 * driver (review-usbdrive 9; review-usbdrive2's round: "the hub code follows the donors exactly or it is not there").
 * What TI's OS does to what nobody uses (gpSP DEVNOTES:7321-7358): a hub with no active child, or a device no driver
 * uses, has the bus suspended a second or two later; a suspended hub has no status pipe (what is plugged into it is
 * never seen), and when the suspended device leaves nothing resumes the port: the transceiver stays asleep until the
 * OTG adapter comes out. As the donors do it:
 *  - awake (g:1977-2010 watch_awake / awake_end): the first time the port is seen at the host's end, the OS's USB is
 *    kept awake for the run (usbshim_awake_set(1): three words of the OS's code, CX II OS 6.4.0.74 only, compared word
 *    for word first); put back as the exit's last USB step and in the abort's stop;
 *  - the transceiver (g:2012-2093 watch_phy): woken when asleep with nothing on the port, or under a device that is
 *    connected and not enabled (nspire_usb_phy_wake, gpSP's nspire_usbcycle.c byte for byte); a port suspended under
 *    a device the OS enabled, its controller running, nothing of ours on it, and only while the OS's code is kept
 *    awake (g:2058: such a suspend is a leftover only then; on another OS it is TI's own): resumed after 300 ms, 3
 *    times a plug at the most (nspire_usb_port_resume); never under what was in before our drivers registered;
 *  - the hub (g:2934-3060 hub_watch, g:3431-3612 hub_poll's parts that need no pad driver): the hub on the port read
 *    as the OS's hub driver keeps it (usbshim_hub_read: reads only), through the controller's bus structure learnt
 *    once (it is never freed) from a device of ours, the drive's or an attached adapter's; its ports' table (a port
 *    connected with no device made of it: news for HUB_PORT_GIVE_MS, then "A hub device didn't start: try another
 *    port"; over-current said once), the OS's own "a hub has news" flag (a flag stuck HUB_NEWS_STUCK_MS is no news),
 *    TI's explore asked every HUB_WATCH_MS with nothing else going on (usbshim_hub_explore), the OS's tick in a game at
 *    least every HUB_TICK_FORCE while a hub is in and no adapter's stream serves the OS (g:4110-4151, its near sleeps
 *    from HUB_TICK_FROM), and the hub's facts for the USB-quiet rule (g:4036-4055 nspire_usbpad_tree: a port waiting,
 *    the news flag, a change of the hub's ports in the last QUIET_CHANGE_MS: usbwatch_tree_busy).
 * Ours, not the donors': the hub's end when the port under it is no longer the OS's working port (g:3463-3497's rule)
 * and a hub whose power fell and that brought nothing in for HUB_BLIP_GRACE_MS after (g:3140-3193's rule, counting the
 * drive's reads as well as the sound's completions) are said ("USB hub stopped: unplug the OTG adapter, plug it in")
 * and nothing else: the donors restart the port's power there (Hub 5), which this program does not do (as decided
 * after review-usbdrive2 N5-N7, N12: the restart's rule had run on hardware only with the donor's
 * hub probe, and a cut can come under a drive whose last write timed out). Not ported either: the come-up's power
 * restart after a wake, the hub burst, the probe, the wedge watch. */
#include <stdio.h>
#include <string.h>
#include "dev_compat.h"
#include "nspire_os.h"
#include "nspire_usbport.h"
#include "dev_usbwatch.h"
#ifdef NSPIRE_HOST
#define USBSHIM_TEST 1   /* the PC: dev_host.c is the OS (usbshim's test hooks) */
#endif
#include "usbshim_awake.h"
#include "usbshim_hub.h"
#include "usbms_platform.h"
#include "ua_os.h"
#include "usbsound.h"
#include "dev_quiet.h"
#include "romsrc.h"

/* the device structures of ours the OS attached (the controller's bus is learnt from them): the drive's
 * (nspire_drive_os.c) and the adapter's (nspire_audio_os.c); on the PC dev_host.c's; NULL when none */
const void *nspire_drive_os_device(void);
const void *nspire_audio_os_device(void);
unsigned nspire_drive_os_callbacks(void);

#define POLL_MS              250     /* PADSTATUS_POLL_MS: the status poll */
#define SUSP_RESUME_AFTER_MS 300     /* g:178 */
#define SUSP_RESUMES_MAX     3       /* g:179 */
#define HUB_TICK_FROM_MS     33      /* g:2714 */
#define HUB_TICK_FORCE_MS    100     /* g:2715 */
#define HUB_TICK_QUIET_MS    250     /* g:2716 */
#define HUB_QUIET_MS         30000   /* g:2717 */
#define HUB_DEAD_MS          700     /* g:2718 */
#define HUB_NEWS_MS          2500    /* g:2734 */
#define HUB_NEWS_STUCK_MS    10000   /* g:2738 */
#define HUB_WATCH_MS         2000    /* g:2777 */
#define HUB_TABLE_MS         250     /* g:2778 */
#define HUB_PORT_GIVE_MS     8000    /* g:2779 */
#define HUB_BLIP_GRACE_MS    3000    /* g:2817 */
#define HUB_NOSTART_TEXT     "A hub device didn't start: try another port"         /* g:2781 */
#define HUB_OVERCUR_TEXT     "Hub draws too much current: use a powered hub"       /* g:2782 */
/* (ours: the donor restarts the port's power instead) */
#define HUB_GONE_TEXT        "USB hub stopped: unplug the OTG adapter, plug it in"
#define OTGCSR_DEV_B_BIT     (1u << 21)
#define OTGCSR_A_VBUS_BIT    (1u << 19)

static int awake_asked, awake_bits;
static int susp_on, susp_resumes;
static uint32_t susp_since, phy_wakes, status_at, last_wires, resumes_all;
static int status_polled;
static const void *bus;
static int (*before_driver)(void);

static int hub_in, hub_news, hub_news_set, hub_news_stuck, hub_forced, hub_overcur_said, hub_gone_said, hub_table_read;
static uint32_t hub_news_at, hub_news_since, hub_force_at, hub_table_at, hub_active_at, hub_ports_w;
static int hub_dead_on;
static uint32_t hub_dead_at;
static uint8_t hub_wait_mask, hub_gave_mask;
static uint32_t hub_wait_at[8];
static uint32_t hub_work;   /* the devices' offers and detaches as we see them: the drive's epoch, the adapter's probes */
static uint32_t tree_at;    /* the hub came, went, or its ports' table changed (g:4040 tree_at) */
static int tree_set;
static int blip_on, blip_watch;
static uint32_t blip_at, blip_back_at, blip_work, blip_traffic, hub_ticks;

static uint32_t ms_since(uint32_t at) { return (uint32_t) ((uint64_t) (nspire_ticks() - at) * 1000 / NSPIRE_TICK_HZ); }

/* the port's words as the pad glue's status decodes them (PocketSNES nspire_padstatus.c:39-69) */
struct port { int kind, host, connected, enabled, suspended, running, resetting; uint32_t w[NSPIRE_USB_RAW]; };
static void read_port(struct port *p)
{
    memset(p, 0, sizeof *p);
    p->kind = nspire_usb_raw(p->w);
    int plugged = nspire_usb_plugged();
    /* (fe/usbfix: only a port read as plugged is at the host's end; one that can't be read, -1, is not: its OTGCSR
     * may read 0, which would look like the host's end and set the awake patch with nothing plugged) */
    if (p->kind == 2) p->host = plugged > 0 && !(p->w[0] & (1u << 21));
    else if (p->kind == 1) p->host = plugged > 0 && !(p->w[0] & (1u << 8));
    else return;
    p->running = p->w[2] & 1;
    p->connected = p->w[4] & 1;
    p->enabled = p->w[4] >> 2 & 1;
    p->suspended = p->w[4] >> 7 & 1;
    p->resetting = p->w[4] >> 8 & 1;
}

static int mine(void) { return usbms_platform_owns_usb() || (usbsound_started() && ua_owns_usb()); }
/* g:3062-3066 hub_traffic: what the hub's devices bring in: the sound's completions and (review-usbdrive2 N5) the
 * drive's reads */
static uint32_t traffic(void)
{
    struct usbsound_stats s;
    uint32_t t = romsrc_drive_reads();
    if (!usbsound_started()) return t;
    usbsound_stats(&s);
    return t + s.completions;
}
static uint32_t work(void) { return hub_work; }

/* g:1977-1993 */
static void watch_awake(const struct port *p)
{
    if (awake_asked || !p->host) return;
    awake_asked = 1;
    awake_bits = usbshim_awake_set(1);
    if (awake_bits == (int) USBSHIM_AWAKE_ALL)
        nspire_link_log("awake: the OS's USB is kept awake for this run (3 words of its code changed, put back at the exit)");
    else if (awake_bits < 0)
        nspire_link_log("awake: not the OS build whose code is known: nothing changed (the transceiver's wake alone)");
    else
        nspire_link_log("awake: the OS's code changed only in part (%d)", awake_bits);
}

void usbwatch_end(void)   /* g:1995-2005 awake_end */
{
    if (!awake_asked || awake_bits <= 0) return;
    awake_bits = usbshim_awake_set(0);
    awake_asked = 0;
    nspire_link_log("awake: the OS's code is put back (%d)", awake_bits);
}

int usbwatch_awake(void) { return awake_asked ? awake_bits : 0; }

/* g:2012-2093, without the come-up's power restart after a wake (nspire_arb_phy_woken: the pad driver's come-up) */
static void watch_phy(const struct port *p)
{
    if (p->kind != 2 || !p->host) { susp_on = 0; return; }
    if (nspire_usbport_changed_counter() != last_wires) { last_wires = nspire_usbport_changed_counter(); susp_resumes = 0; }
    if (p->connected && p->enabled && p->suspended && !p->resetting) {
        /* (r19-usb) the OS's own suspend with its controller stopped is the OS's (what was in before the start); one
         * with the controller running, under a device the OS enabled and nothing of ours on it: resumed */
        if (!p->running || mine() || hub_in || (before_driver && before_driver()) || awake_bits != (int) USBSHIM_AWAKE_ALL) {
            susp_on = 0;   /* (review-usbdrive2 N8: g:2058's awake_bits == 7) */
            return;
        }
        if (!susp_on) { susp_on = 1; susp_since = nspire_ticks(); }
        if (susp_resumes < SUSP_RESUMES_MAX && ms_since(susp_since) >= SUSP_RESUME_AFTER_MS) {
            int r = nspire_usb_port_resume();
            if (r >= 0) {
                susp_resumes++;
                resumes_all++;
                susp_since = nspire_ticks();
                nspire_link_log("usb: the port was suspended under a device the OS enabled (PORTSC %08lx): %s (%u)",
                                (unsigned long) p->w[4], r > 0 ? "resumed" : "resume asked, the suspend bit stayed",
                                (unsigned) resumes_all);
            }
        }
        return;
    }
    susp_on = 0;
    if (nspire_usb_phy_asleep() <= 0 || !nspire_usb_phy_wake()) return;
    phy_wakes++;
    nspire_link_log("usb: the transceiver was asleep with %s (USBCMD %08lx PORTSC %08lx): woken (%u)",
                    p->connected ? "a device waiting on it" : "nothing on the port", (unsigned long) p->w[2],
                    (unsigned long) p->w[4], (unsigned) phy_wakes);
}

static void tree_changed(void) { tree_set = 1; tree_at = nspire_ticks(); }

/* g:3140-3193 hub_power_watch: the port's power under the hub, and once it is back whether anything on it still
 * answers; a hub that does not is said (ours: the donor's hub_recover_ask restarts the port's power) */
static uint32_t flow_last, flow_at;
static int flow_set, blip_flowing;
static void power_watch(const struct port *p)
{
    if (p->kind != 2 || (p->w[0] & OTGCSR_DEV_B_BIT)) return;
    /* review-usbdrive3 R8: when something on the hub last brought data in (a read, the sound's completions) */
    uint32_t t = traffic();
    if (!flow_set || t != flow_last) { flow_set = 1; flow_last = t; flow_at = nspire_ticks(); }
    int off = !(p->w[0] & OTGCSR_A_VBUS_BIT);
    if (off && !blip_on) {
        blip_on = 1;
        blip_watch = 0;
        blip_at = nspire_ticks();
        blip_flowing = ms_since(flow_at) < HUB_BLIP_GRACE_MS;
        nspire_link_log("hub: the port's power fell under the hub (OTGCSR %08lx OTGISR %08lx)", (unsigned long) p->w[0],
                        (unsigned long) p->w[1]);
        return;
    }
    if (!off && blip_on) {
        blip_on = 0;
        blip_watch = 1;
        blip_back_at = nspire_ticks();
        blip_work = work();
        blip_traffic = traffic();
        nspire_link_log("hub: the port's power is back (seen off for %u ms between looks)", (unsigned) ms_since(blip_at));
        return;
    }
    if (!blip_watch) return;
    if (traffic() != blip_traffic) {
        blip_watch = 0;
        nspire_link_log("hub: after the power fell its devices still bring data in: the hub is left as it is");
    } else if (work() != blip_work) {
        blip_watch = 0;
        nspire_link_log("hub: after the power fell the OS offered or detached a device itself: left to it");
    } else if (ms_since(blip_back_at) >= HUB_BLIP_GRACE_MS) {
        blip_watch = 0;
        if (!blip_flowing) {
            /* (R8: nothing was flowing before the fall either, at the list say: silence proves nothing) */
            nspire_link_log("hub: after the power fell nothing on the hub brought data in %u ms, nor before it: not said",
                            HUB_BLIP_GRACE_MS);
            return;
        }
        nspire_link_log("hub: after the power fell nothing on the hub answered %u ms: said (no power restart here)",
                        HUB_BLIP_GRACE_MS);
        if (!hub_gone_said) { hub_gone_said = 1; nspire_osd_message("%s", HUB_GONE_TEXT); }
    }
}

/* g:2934-3060 hub_watch: the ports' table and the OS asked to look */
static void hub_table(void)
{
    struct usbshim_hub_info h;
    uint32_t now = nspire_ticks();
    if (hub_table_read && ms_since(hub_table_at) < HUB_TABLE_MS) return;
    hub_table_read = 1;
    hub_table_at = now;
    memset(&h, 0, sizeof h);
    if (usbshim_hub_read(bus, &h) != 1) return;
    unsigned n = h.nports < 8 ? h.nports : 8;
    uint32_t w = 0;
    int waiting = 0, overcur = 0;
    for (unsigned i = 0; i < n; i++) {
        unsigned b = h.port[i];
        if (i < 4) w |= (uint32_t) b << (8 * i);
        if (b & USBSHIM_HUBP_OVERCUR) overcur = 1;
        if ((b & USBSHIM_HUBP_CONNECTED) && !(b & USBSHIM_HUBP_DEVICE)) {
            if (!(hub_wait_mask & (1u << i))) { hub_wait_mask |= (uint8_t) (1u << i); hub_wait_at[i] = now; }
            if (ms_since(hub_wait_at[i]) < HUB_PORT_GIVE_MS) waiting = 1;
            else if (!(hub_gave_mask & (1u << i))) {
                hub_gave_mask |= (uint8_t) (1u << i);
                nspire_link_log("hub: port %u: connected %u ms and the OS has made no device of it: it does not start", i + 1,
                                HUB_PORT_GIVE_MS);
                nspire_osd_message("%s", HUB_NOSTART_TEXT);
            }
        } else {
            hub_wait_mask &= (uint8_t) ~(1u << i);
            hub_gave_mask &= (uint8_t) ~(1u << i);
        }
    }
    if (overcur && !hub_overcur_said) {
        hub_overcur_said = 1;
        nspire_link_log("hub: the hub reports over-current on a port");
        nspire_osd_message("%s", HUB_OVERCUR_TEXT);
    } else if (!overcur) hub_overcur_said = 0;
    if (w != hub_ports_w) {
        hub_ports_w = w;
        hub_active_at = now;
        tree_changed();
        nspire_link_log("hub: %u ports, their bytes %08lx, %u active%s", n, (unsigned long) w, (unsigned) h.active,
                        h.suspended ? ", the hub suspended" : "");
    }
    if (waiting) { hub_news = 1; hub_news_at = now; }
}

static void hub_out(const char *why)
{
    hub_in = hub_news = hub_forced = hub_news_set = hub_news_stuck = 0;
    hub_wait_mask = hub_gave_mask = 0;
    blip_on = blip_watch = 0;
    hub_ports_w = 0;
    tree_changed();
    nspire_link_log("hub: %s", why);
}

/* g:3431-3612 hub_poll: in, out, the port under it; the power; the news flag; then the table and the look */
static void hub_poll(const struct port *p)
{
    /* the bus learnt again at every offer of ours, as the donor keeps it from every offer (backend_os.c:857-865
     * note_bus; review-usbdrive3 R6: the OTG adapter replugged may give the controller a new structure); an adapter's
     * device only while the adapter is attached (review-usbdrive2 N11: its pointer can outlive a device pulled between
     * its interfaces' offers) */
    static uint32_t epoch_seen, probes_seen, learnt_epoch, learnt_probes;
    static int learnt;
    uint32_t e = usbms_platform_attached(), pr = ua_seen_probes();
    if (e != epoch_seen || pr != probes_seen) { epoch_seen = e; probes_seen = pr; hub_work++; }
    if (!learnt || e != learnt_epoch || pr != learnt_probes) {
        const void *d = nspire_drive_os_device();
        if (!d && usbsound_started() && ua_attached()) d = nspire_audio_os_device();
        const void *b = d ? usbshim_explore_bus(d) : NULL;
        if (b) {
            if (b != bus) nspire_link_log("hub: the controller's bus structure learnt from a device of ours");
            bus = b;
            learnt = 1;
            learnt_epoch = e;
            learnt_probes = pr;
        }
    }
    struct usbshim_hub_info h;
    int now_in = bus && p->host && usbshim_hub_read(bus, &h) == 1;
    if (now_in && !hub_in) {
        hub_in = 1;
        hub_dead_on = hub_gone_said = 0;
        hub_force_at = hub_active_at = nspire_ticks();
        tree_changed();
        nspire_link_log("hub: a USB hub on the port (%u ports): its devices come by the OS's offers", (unsigned) h.nports);
    } else if (!now_in && hub_in)
        hub_out("the USB hub left the port");
    if (!hub_in) return;
    /* the port under the hub no longer the OS's working port, HUB_DEAD_MS of it: connected and not enabled with no
     * reset under way, or held suspended with its controller stopped (g:3463-3497's rule); said (the donor's arbiter
     * restarts the port there; nothing does here) */
    if (p->kind == 2 && p->connected && !p->resetting && (!p->enabled || (p->suspended && !p->running)) && !mine()) {
        if (!hub_dead_on) { hub_dead_on = 1; hub_dead_at = nspire_ticks(); }
        else if (ms_since(hub_dead_at) >= HUB_DEAD_MS) {
            hub_dead_on = 0;
            hub_out("the port under the hub is no longer the OS's working port: the hub's mode ends");
            nspire_link_log("hub: (USBCMD %08lx PORTSC %08lx)", (unsigned long) p->w[2], (unsigned long) p->w[4]);
            if (!hub_gone_said) { hub_gone_said = 1; nspire_osd_message("%s", HUB_GONE_TEXT); }
            return;
        }
    } else hub_dead_on = 0;
    power_watch(p);
    /* the OS's own "a hub has news" (g:3524-3576); a flag our own ask set is not news */
    int pending = usbshim_explore_pending(bus);
    if (pending <= 0) hub_forced = 0;
    if (pending > 0 && !hub_forced) {
        if (!hub_news_set) { hub_news_set = 1; hub_news_since = nspire_ticks(); }
        if (hub_news_stuck) {}
        else if (ms_since(hub_news_since) >= HUB_NEWS_STUCK_MS) {
            hub_news_stuck = 1;
            hub_news = 0;
            nspire_link_log("hub: the OS's \"a hub has news\" flag stayed set %u ms through the OS's ticks: no more ticks for "
                            "it until it clears", HUB_NEWS_STUCK_MS);
        } else { hub_news = 1; hub_news_at = hub_active_at = nspire_ticks(); }
    } else {
        if (!hub_forced) hub_news_set = hub_news_stuck = 0;
        if (hub_news && ms_since(hub_news_at) >= HUB_NEWS_MS) hub_news = 0;
    }
    hub_table();
    /* the OS asked to look at the hub's ports again (g:3047-3059) */
    if (!hub_news && !hub_forced && ms_since(hub_force_at) >= HUB_WATCH_MS) {
        hub_force_at = nspire_ticks();
        if (usbshim_hub_explore(bus) == 0) hub_forced = 1;
    }
}

void usbwatch_poll(void)
{
    struct port p;
    if (status_polled && ms_since(status_at) < POLL_MS) return;
    status_polled = 1;
    status_at = nspire_ticks();
    read_port(&p);
    watch_awake(&p);
    hub_poll(&p);
    watch_phy(&p);
}

int usbwatch_hub(void) { return hub_in; }

/* review-usbdrive2 N1, gpSP's nspire_usbpad_tree (g:4036-4055) and nspire_usbquiet.c:35-58's words: the hub's tree
 * busy for the USB-quiet rule (a hub port connected with no device made of it yet, until given up; the OS's "a hub
 * port changed" flag; the hub come, gone or its ports changed in the last QUIET_CHANGE_MS); NULL when quiet. Looked
 * at as it is now (the table is read at most every HUB_TABLE_MS) */
const char *usbwatch_tree_busy(void)
{
    static char why[64];
    if (hub_in && (hub_wait_mask & ~hub_gave_mask)) return "a device on a hub port not set up yet";
    if (hub_in && hub_news) return "the OS's flag: a hub port changed";
    if (tree_set) {
        uint32_t since = ms_since(tree_at);
        if (since < QUIET_CHANGE_MS) {
            snprintf(why, sizeof why, "a hub's ports changed %u ms ago", (unsigned) since);
            return why;
        }
    }
    return NULL;
}

/* g:4110-4151: in a game's frame, with nothing else asking, the OS's tick at least every HUB_TICK_FORCE while a hub
 * is in (HUB_TICK_QUIET once nothing came or went HUB_QUIET_MS), every pass while it has news; not while a sound
 * adapter's stream serves the OS (g:4119 nspire_audio_serves_os: its sleeps give the OS that time; review-usbdrive2
 * N13: an idle adapter does not). Its cost, the donor's measure: 80-100 ms of each second (TESTING 12.4) */
int usbwatch_os_time(void)
{
    if (!hub_in || !nspire_timer_runs() || usbsound_serves_os()) return 0;
    uint32_t force_ms = ms_since(hub_active_at) < HUB_QUIET_MS ? HUB_TICK_FORCE_MS : HUB_TICK_QUIET_MS;
    uint32_t from_ms = force_ms == HUB_TICK_FORCE_MS ? HUB_TICK_FROM_MS : HUB_TICK_FORCE_MS;
    uint32_t force = (uint32_t) ((uint64_t) NSPIRE_TICK_HZ * force_ms / 1000), from = (uint32_t) ((uint64_t) NSPIRE_TICK_HZ * from_ms / 1000);
    uint32_t since = nspire_os_since_sleep();
    if (hub_news) force = from = 0;   /* (news: the tick on every pass, g:3769) */
    /* (near tries from HUB_TICK_FROM: a sleep only when the OS's next tick is close, g:4146-4148) */
    int r = since >= force ? nspire_os_sleep() : since >= from && nspire_os_sleep_near(nspire_os_near_wait(since, from, force));
    hub_ticks += r != 0;
    return r;
}
uint32_t usbwatch_hub_ticks(void) { return hub_ticks; }

void usbwatch_set_before_driver(int (*fn)(void)) { before_driver = fn; }
