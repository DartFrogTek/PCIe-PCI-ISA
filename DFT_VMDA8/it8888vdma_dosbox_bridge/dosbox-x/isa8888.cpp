/*
 * DOSBox-X glue for the ISA8888 bridge: real ISA card passthrough.
 *
 * Guest port I/O in the configured ranges goes to the real card through the
 * it8888vdma driver; guest 8237 DMA on the card's channel is carried by an
 * IT8888 DDMA transfer; the card's IRQ is raised on the emulated PIC.
 * All of the logic is in isa8888_bridge.c; this file only adapts it to
 * DOSBox-X (config section, I/O handlers, DmaChannel, PIC, 1 ms tick).
 *
 * Files: isa8888.cpp isa8888_bridge.[ch] isa8888_backend_win32.[ch]
 *        it8888_public.h   (all in src/hardware/)
 */
#include <string.h>
#include <string>

#include "dosbox.h"
#include "inout.h"
#include "logging.h"
#include "mem.h"
#include "paging.h"
#include "pic.h"
#include "dma.h"
#include "timer.h"
#include "setup.h"
#include "control.h"

#include "isa8888_bridge.h"
#include "isa8888_backend_win32.h"

void Null_Init(Section *sec);

static struct {
    isa8888_bridge *br = NULL;
    isa8888_backend be;
    isa8888_config cfg;
    bool backend_open = false;
    bool dma_hooked = false;
    bool tick_added = false;
    bool dead_reported = false;
    IO_ReadHandleObject rd[ISA8888_MAX_RANGES];
    IO_WriteHandleObject wr[ISA8888_MAX_RANGES];
} isa;

/* ---- emulator side of the bridge ---- */

static void host_raise_irq(void *, unsigned irq) { PIC_ActivateIRQ(irq); }
static void host_lower_irq(void *, unsigned irq) { PIC_DeActivateIRQ(irq); }

static int host_dma_get(void *, unsigned ch, isa8888_dma_state *st) {
    DmaChannel *c = GetDMAChannel((uint8_t)ch);
    if (c == NULL) return -1;
    memset(st, 0, sizeof(*st));
    st->page_base = c->pagebase;
    st->base_addr = c->baseaddr;
    st->cur_addr = (uint16_t)c->curraddr;
    st->base_count = c->basecnt;
    st->cur_count = c->currcnt;
    st->masked = c->masked ? 1 : 0;
    st->autoinit = c->autoinit ? 1 : 0;
    st->decrement = c->increment ? 0 : 1;
    st->dir = c->transfer_mode; /* DMAT_WRITE=1 (to memory), DMAT_READ=2 */
    st->tc = c->tcount ? 1 : 0;
    st->is16 = c->DMA16 ? 1 : 0;
    return 0;
}

static void host_dma_set(void *, unsigned ch, const isa8888_dma_state *st) {
    DmaChannel *c = GetDMAChannel((uint8_t)ch);
    if (c == NULL) return;
    /* Plain field updates: SetMask()/ReachedTC() would call back into us. */
    c->curraddr = st->cur_addr;
    c->currcnt = st->cur_count;
    if (st->tc) c->tcount = true;
    c->masked = st->masked != 0;
}

static void host_mem_read(void *, uint32_t phys, uint8_t *dst, uint32_t n) {
    const uint64_t limit = (uint64_t)MEM_TotalPages() * 4096u;
    if ((uint64_t)phys + n > limit) {
        memset(dst, 0x80, n);
        return;
    }
    memcpy(dst, MemBase + phys, n);
}

static void host_log(void *, int level, const char *msg) {
    if (level == ISA8888_LOG_DEBUG)
        LOG(LOG_MISC, LOG_DEBUG)("ISA8888: %s", msg);
    else
        LOG_MSG("ISA8888: %s%s", level == ISA8888_LOG_ERROR ? "ERROR: " : "", msg);
}

/* ---- DOSBox-X callbacks ---- */

static Bitu isa8888_port_read(Bitu port, Bitu /*iolen*/) {
    return isa.br ? isa8888_io_read(isa.br, (uint16_t)port) : 0xFF;
}

static void isa8888_port_write(Bitu port, Bitu val, Bitu /*iolen*/) {
    if (isa.br) isa8888_io_write(isa.br, (uint16_t)port, (uint8_t)val);
}

static void isa8888_dma_callback(DmaChannel *chan, DMAEvent event) {
    if (!isa.br) return;
    if (event == DMA_MASKED)
        isa8888_dma_mask_event(isa.br, chan->channum, 1);
    else if (event == DMA_UNMASKED)
        isa8888_dma_mask_event(isa.br, chan->channum, 0);
}

static void isa8888_hook_dma(void) {
    if (isa.dma_hooked || isa.cfg.dma < 0) return;
    DmaChannel *c = GetDMAChannel((uint8_t)isa.cfg.dma);
    if (c == NULL) return; /* 8237 not up yet; the tick retries */
    isa.dma_hooked = true;
    c->Register_Callback(isa8888_dma_callback);
}

static void isa8888_tick_handler(void) {
    if (!isa.br) return;
    isa8888_hook_dma();
    isa8888_tick(isa.br);
    if (!isa.dead_reported && isa8888_is_dead(isa.br)) {
        isa.dead_reported = true;
        LOG_MSG("ISA8888: bridge disabled. Close DOSBox-X and reboot before using the card again.");
    }
}

/* ---- lifetime ---- */

static void isa8888_stop(void) {
    if (isa.tick_added) {
        TIMER_DelTickHandler(isa8888_tick_handler);
        isa.tick_added = false;
    }
    if (isa.dma_hooked && isa.cfg.dma >= 0) {
        DmaChannel *c = GetDMAChannel((uint8_t)isa.cfg.dma);
        if (c != NULL) c->Register_Callback(NULL);
    }
    isa.dma_hooked = false;
    for (int i = 0; i < ISA8888_MAX_RANGES; i++) {
        isa.rd[i].Uninstall();
        isa.wr[i].Uninstall();
    }
    if (isa.br) {
        isa8888_stats st;
        isa8888_get_stats(isa.br, &st);
        LOG_MSG("ISA8888: %llu port reads, %llu port writes, %u DDMA transfers (%llu bytes, %u timeouts), %u IRQs, %u watchdog finishes",
                (unsigned long long)st.port_reads, (unsigned long long)st.port_writes,
                (unsigned)st.ddma_arms, (unsigned long long)st.dma_bytes, (unsigned)st.ddma_timeouts,
                (unsigned)st.irqs_raised, (unsigned)isa8888_win32_watchdog_count(&isa.be));
        isa8888_destroy(isa.br); /* finishes any armed channel first */
        isa.br = NULL;
    }
    if (isa.backend_open) {
        isa8888_win32_close(&isa.be);
        isa.backend_open = false;
    }
}

static void isa8888_start(Section *sec) {
    Section_prop *section = static_cast<Section_prop *>(sec);
    if (!section->Get_bool("enabled")) return;

    std::string card = section->Get_string("card");
    int kind = ISA8888_CARD_GENERIC;
    if (card == "gus") kind = ISA8888_CARD_GUS;
    else if (card == "sb") kind = ISA8888_CARD_SB;
    else if (card != "generic") LOG_MSG("ISA8888: unknown card '%s', using generic", card.c_str());

    isa8888_config_defaults(&isa.cfg, kind);
    const unsigned base = (unsigned)section->Get_hex("base");
    if (base != 0) isa.cfg.base = (uint16_t)base;
    isa.cfg.irq = section->Get_int("irq");
    isa.cfg.dma = section->Get_int("dma");
    isa.cfg.ddma_rate = (uint32_t)section->Get_int("ddma rate");
    const uint16_t alias = (uint16_t)section->Get_hex("alias");

    std::string ports = section->Get_string("ports");
    if (ports.empty()) {
        char tmp[64];
        if (kind == ISA8888_CARD_GUS)
            sprintf(tmp, "%x-%x,%x-%x", isa.cfg.base, isa.cfg.base + 0xF, isa.cfg.base + 0x100, isa.cfg.base + 0x107);
        else if (kind == ISA8888_CARD_SB)
            sprintf(tmp, "%x-%x,388-38b", isa.cfg.base, isa.cfg.base + 0xF);
        else
            tmp[0] = 0;
        ports = tmp;
    }
    if (isa8888_config_parse_ports(&isa.cfg, ports.c_str(), alias) != 0 || isa.cfg.n_ranges == 0) {
        LOG_MSG("ISA8888: bad or empty port list '%s', bridge not started", ports.c_str());
        return;
    }

    char err[160];
    if (isa8888_win32_open(&isa.be, err, sizeof(err)) != 0) {
        LOG_MSG("ISA8888: %s. Bridge not started.", err);
        return;
    }
    isa.backend_open = true;

    isa8888_host host;
    memset(&host, 0, sizeof(host));
    host.raise_irq = host_raise_irq;
    host.lower_irq = host_lower_irq;
    host.dma_get = host_dma_get;
    host.dma_set = host_dma_set;
    host.mem_read = host_mem_read;
    host.log = host_log;

    isa.br = isa8888_create(&isa.cfg, &isa.be, &host);
    if (isa.br == NULL) {
        LOG_MSG("ISA8888: could not create the bridge");
        isa8888_stop();
        return;
    }

    /* Byte handlers only: DOSBox-X splits word I/O into two byte accesses,
       low port first, which is what the cards expect. */
    for (int i = 0; i < isa.cfg.n_ranges; i++) {
        const isa8888_port_range &r = isa.cfg.ranges[i];
        const Bitu count = (Bitu)(r.guest_last - r.guest_first) + 1u;
        isa.rd[i].Install(r.guest_first, isa8888_port_read, IO_MB, count);
        isa.wr[i].Install(r.guest_first, isa8888_port_write, IO_MB, count);
        LOG_MSG("ISA8888: guest ports %03X-%03X -> real %04X-%04X",
                r.guest_first, r.guest_last, r.host_first, (unsigned)(r.host_first + count - 1));
    }
    isa.dead_reported = false;
    isa8888_hook_dma();
    TIMER_AddTickHandler(isa8888_tick_handler);
    isa.tick_added = true;
    LOG_MSG("ISA8888: %s card at %03Xh, IRQ %d, DMA %d", card.c_str(), isa.cfg.base, isa.cfg.irq, isa.cfg.dma);
}

static void ISA8888_ShutDown(Section * /*sec*/) { isa8888_stop(); }

static void ISA8888_OnReset(Section * /*sec*/) {
    isa8888_stop();
    isa8888_start(control->GetSection("isa8888"));
}

void ISA8888_Init() {
    LOG(LOG_MISC, LOG_DEBUG)("Initializing ISA8888 passthrough");
    AddExitFunction(AddExitFunctionFuncPair(ISA8888_ShutDown), true);
    AddVMEventFunction(VM_EVENT_RESET, AddVMEventFunctionFuncPair(ISA8888_OnReset));
}

/* Called from DOSBOX_SetupConfigSections(). */
void ISA8888_AddConfigSection(void) {
    Section_prop *secprop = control->AddSection_prop("isa8888", &Null_Init, false);
    Prop_bool *Pbool;
    Prop_string *Pstring;
    Prop_hex *Phex;
    Prop_int *Pint;

    Pbool = secprop->Add_bool("enabled", Property::Changeable::OnlyAtStart, false);
    Pbool->Set_help("Pass a real ISA card behind the ISA8888 (IT8888) bridge through to the guest.\n"
                    "Needs Windows and the it8888vdma driver. Turn off the emulated device that\n"
                    "uses the same ports (sbtype=none, gus=false, oplmode=none).");

    const char *cards[] = { "generic", "gus", "sb", 0 };
    Pstring = secprop->Add_string("card", Property::Changeable::OnlyAtStart, "generic");
    Pstring->Set_values(cards);
    Pstring->Set_help("What the card is:\n"
                      "  generic  port I/O only (AdLib/OPL, MPU-401 output, card setup tools)\n"
                      "  gus      Gravis Ultrasound / PicoGUS in GUS mode: ports, IRQ, DMA sample upload\n"
                      "  sb       Sound Blaster / PicoGUS in SB mode: ports, IRQ, 8-bit DMA playback");

    Phex = secprop->Add_hex("base", Property::Changeable::OnlyAtStart, 0);
    Phex->Set_help("Base port the guest uses for the card (0 = 240 for gus, 220 for sb).");

    Pint = secprop->Add_int("irq", Property::Changeable::OnlyAtStart, 5);
    Pint->Set_help("IRQ raised in the guest for the card (-1 = none).");

    Pint = secprop->Add_int("dma", Property::Changeable::OnlyAtStart, 1);
    Pint->Set_help("8-bit DMA channel the card is jumpered/configured for: 1 or 3 (-1 = no DMA).\n"
                   "Only a channel the card really drives may be used.");

    Pstring = secprop->Add_string("ports", Property::Changeable::OnlyAtStart, "");
    Pstring->Set_help("Guest ports to pass through, hex, e.g. 220-22f,388-38b,1d0-1d2.\n"
                      "Empty = the usual ports for the card type.");

    Phex = secprop->Add_hex("alias", Property::Changeable::OnlyAtStart, 0x8000);
    Phex->Set_help("Added to a guest port to get the real port (the high alias window the\n"
                   "bridges forward to the IT8888; 8000 with the standard it8888ctl setup).");

    Pint = secprop->Add_int("ddma rate", Property::Changeable::OnlyAtStart, 100000);
    Pint->Set_help("Expected DDMA throughput in bytes per second, used to time GUS uploads.");
}
