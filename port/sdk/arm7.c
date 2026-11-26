// The DS's second processor, as far as the game can see it: the PXI link (NitroSDK pxi_fifo.c) and the ARM7's
// answers on each channel. On the DS the ARM7 runs its own program and talks to the ARM9 over a 16-word FIFO; here a
// word the game sends is handled at once on the game's thread. A reply is the receive interrupt: it calls the game's
// callback for the tag right away when interrupts are on, and otherwise once the game turns them back on
// (port_os_defer), as the SDK expects when it sends with interrupts off and marks the request busy after the send.
//
// The ARM7 claims every channel (OSSystemWork.pxiHandleChecker[1]), so the SDK's `while
// (!PXI_IsCallbackReady(tag, PXI_PROC_ARM7))` waits fall through. A channel without a handler below logs its first
// word and gets no reply.
//
// Channels and what the ARM7 answers (NitroSDK's request layouts, as the decomp's SDK sends them):
//   FS 11      card requests: a request type word (CARD_REQ_INIT is followed by the command block's address). The
//              block's backup reads and writes go to the save file. Done is a reply with the error flag set
//              (CARDi_OnFifoRecv).
//   PM 8       SPI packets (start bit 25, end bit 24, command in bits 8..14 of the first word): a reply of the
//              command and result 0 (success); register reads answer both backlights on (power control) or 0.
//   CTRDG 13   the module-info request: data 1 (CTRDGi_CallbackForInitModuleInfo). No cartridge is inserted.
//   TOUCH 6    the same packets: a sample of the Vita touch screen, then the reply.
//   SOUND 7    a command list's address: the sound driver (port/sdk/sound.c) runs it and advances the shared
//              work's finished tag. Its alarms reply on this channel.
#include "port.h"

#include <stdint.h>
#include <string.h>
#include "hostapi.h"

typedef void (*PXIFifoCallback)(int tag, uint32_t data, int err);

enum { TAG_TOUCHPANEL = 6, TAG_SOUND = 7, TAG_PM = 8, TAG_FS = 11, TAG_CTRDG = 13 };

static PXIFifoCallback s_callbacks[32];
#define HANDLE_CHECKER(proc) (*(volatile uint32_t *) DS_PTR(0x027ffc00 + 0x388 + 4 * (proc)))

typedef struct {
    int tag;
    uint32_t data;
    int err;
} Reply;
static Reply s_replies[64];
static unsigned s_reply_next;

static void deliver(void *p) {
    Reply *r = p;
    if (s_callbacks[r->tag & 31]) {
        s_callbacks[r->tag & 31](r->tag, r->data, r->err);
    }
}

static void reply(int tag, uint32_t data, int err) {
    Reply *r = &s_replies[s_reply_next++ % 64];
    r->tag = tag;
    r->data = data;
    r->err = err;
    if (port_os_irq_ready()) {
        bool was = port_os_enter_irq();
        deliver(r);
        port_os_leave_irq(was);
    } else {
        port_os_defer(deliver, r);
    }
}

// ------------------------------------------------------------------------------------------------ the link
// The callback table starts empty and init leaves it alone: PM, TP, CTRDG, WM and OS_Reset call PXI_Init again, and
// in this port CARD_Init registers the card's callback before the game's first PXI_Init, so clearing the table there
// would leave the card's replies unheard (the game then sleeps in CARDi_Request at boot, display off).
void PXI_InitFifo(void) {
    uint32_t mine = 0;
    for (int i = 0; i < 32; i++) {
        if (s_callbacks[i]) mine |= 1u << i;
    }
    HANDLE_CHECKER(0) = mine;
    HANDLE_CHECKER(1) = 0xfffffffe;
}

void PXI_Init(void) { PXI_InitFifo(); }

void PXI_SetFifoRecvCallback(int tag, PXIFifoCallback callback) {
    s_callbacks[tag & 31] = callback;
    if (callback) {
        HANDLE_CHECKER(0) |= 1u << (tag & 31);
    } else {
        HANDLE_CHECKER(0) &= ~(1u << (tag & 31));
    }
}

int PXI_IsCallbackReady(int tag, int proc) { return (HANDLE_CHECKER(proc & 1) >> (tag & 31)) & 1; }

void PXIi_HandlerRecvFifoNotEmpty(void) {}

// ------------------------------------------------------------------------------------------------ FS: card and save
// CARDiCommandArg, this SDK's layout.
typedef struct {
    int32_t result;
    int32_t type;
    uint32_t id;
    uint32_t src;
    uint32_t dest;
    uint32_t len;
} CardCommand;

#define SAVE_SIZE 0x10000 // the largest backup device the SDK knows for a game this size; the file keeps what is used
static uint8_t s_save[SAVE_SIZE];
static uint32_t s_save_used;
static int s_save_loaded;
static CardCommand *s_card_cmd;
static int s_card_wait_block;

static void save_load(void) {
    if (s_save_loaded) return;
    s_save_loaded = 1;
    memset(s_save, 0xff, sizeof(s_save));
    s_save_used = hapi_save_read(s_save, sizeof(s_save));
}

static void card_request(uint32_t req) {
    CardCommand *c = s_card_cmd;
    if (!c) return;
    save_load();
    int32_t result = 0; // CARD_RESULT_SUCCESS
    switch (req) {
    case 6: // CARD_REQ_READ_BACKUP: src is the device offset
        if (c->src < SAVE_SIZE) {
            uint32_t n = c->len < SAVE_SIZE - c->src ? c->len : SAVE_SIZE - c->src;
            memcpy((void *) (uintptr_t) c->dest, s_save + c->src, n);
        }
        break;
    case 7: // CARD_REQ_WRITE_BACKUP
    case 8: // CARD_REQ_PROGRAM_BACKUP
        if (c->dest < SAVE_SIZE) {
            uint32_t n = c->len < SAVE_SIZE - c->dest ? c->len : SAVE_SIZE - c->dest;
            memcpy(s_save + c->dest, (const void *) (uintptr_t) c->src, n);
            if (c->dest + n > s_save_used) s_save_used = c->dest + n;
            hapi_save_write(s_save, s_save_used);
        }
        break;
    case 9: // CARD_REQ_VERIFY_BACKUP
        if (c->dest < SAVE_SIZE && c->len <= SAVE_SIZE - c->dest &&
            memcmp(s_save + c->dest, (const void *) (uintptr_t) c->src, c->len) != 0) {
            result = 1; // CARD_RESULT_FAILURE
        }
        break;
    default: // INIT, IDENTIFY, erase, status: nothing to do for a file
        break;
    }
    c->result = result;
    reply(TAG_FS, 0, 1);
}

static void card_word(uint32_t data) {
    if (s_card_wait_block) {
        s_card_wait_block = 0;
        s_card_cmd = (CardCommand *) (uintptr_t) data;
        card_request(0);
        return;
    }
    if (data == 0) { // CARD_REQ_INIT: the command block's address follows
        s_card_wait_block = 1;
        return;
    }
    card_request(data);
}

// ------------------------------------------------------------------------------------------------ PM
static uint32_t s_pm_first;

static void pm_word(uint32_t data) {
    if (data & 0x02000000) {
        s_pm_first = data;
    }
    if (!(data & 0x01000000)) {
        return;
    }
    uint32_t command = (s_pm_first >> 8) & 0x7f;
    if (command == 0x65) { // register read: the value comes back under REG0VALUE + the register number
        uint32_t reg = s_pm_first & 3;
        uint32_t value = reg == 0 ? 0x0c : 0; // power control: both backlights on (PMIC_CTL_BKLT1, BKLT2)
        reply(TAG_PM, (0x70 + reg) << 8 | value, 0);
        return;
    }
    reply(TAG_PM, command << 8, 0);
}

// ------------------------------------------------------------------------------------------------ touch panel
// SPI packets like PM's. A sample goes into OSSystemWork.touch_panel (x: 12 bits, y: 12 bits, touch, validity) in
// raw units of 16 per screen dot, then the reply (end bit, command, result 0) tells TPi_TpCallback to copy it.
// Auto sampling (TP_RequestAutoSamplingStart, how the game reads the stylus): after AUTO_ON the ARM7 takes FREQUENCY
// samples a frame and announces each with an AUTO_SAMPLING word, on which the SDK copies the sample into the next
// slot of the game's ring. port_tp_vblank (called by platform/frame.c each VBlank) does that.
static uint32_t s_tp_first;
static unsigned s_tp_auto; // samples a frame, 0 when off

static void tp_sample(void) {
    PortInput in;
    port_input_get(&in);
    uint32_t x = in.touching ? (uint32_t) in.touch_x << 4 : 0, y = in.touching ? (uint32_t) in.touch_y << 4 : 0;
    uint32_t word = (x & 0xfff) | (y & 0xfff) << 12 | (uint32_t) (in.touching ? 1 : 0) << 24;
    volatile uint16_t *tp = (volatile uint16_t *) DS_PTR(0x027ffc00 + 0x3aa);
    tp[0] = (uint16_t) word;
    tp[1] = (uint16_t) (word >> 16);
}

static void tp_word(uint32_t data) {
    if (data & 0x02000000) {
        s_tp_first = data;
    }
    if (!(data & 0x01000000)) {
        return;
    }
    uint32_t command = (s_tp_first >> 8) & 0x7f;
    if (command == 0) { // SPI_PXI_COMMAND_TP_SAMPLING
        tp_sample();
    } else if (command == 1) { // SPI_PXI_COMMAND_TP_AUTO_ON
        s_tp_auto = s_tp_first & 0xff;
        if (s_tp_auto == 0 || s_tp_auto > 4) s_tp_auto = 1;
        port_log("arm7: touch auto-sampling on, %u a frame", s_tp_auto);
    } else if (command == 2) { // SPI_PXI_COMMAND_TP_AUTO_OFF
        s_tp_auto = 0;
    }
    reply(TAG_TOUCHPANEL, 0x01000000 | command << 8, 0);
}

void port_tp_vblank(void) {
    for (unsigned i = 0; i < s_tp_auto; i++) {
        tp_sample();
        reply(TAG_TOUCHPANEL, 0x10 << 8, 0); // SPI_PXI_COMMAND_TP_AUTO_SAMPLING
    }
}

// ------------------------------------------------------------------------------------------------ sound
// The sound driver (port/sdk/sound.c) runs each command list and advances the shared work's finished tag; its
// alarms answer on this channel.
void port_snd_pxi_word(uint32_t data);
void port_arm7_reply(int tag, uint32_t data) { reply(tag, data, 0); }

// ------------------------------------------------------------------------------------------------ dispatch
int PXI_SendWordByFifo(int tag, uint32_t data, int err) {
    (void) err;
    switch (tag) {
    case TAG_FS: card_word(data); break;
    case TAG_PM: pm_word(data); break;
    case TAG_TOUCHPANEL: tp_word(data); break;
    case TAG_CTRDG: reply(TAG_CTRDG, 1, 0); break;
    case TAG_SOUND: port_snd_pxi_word(data); break;
    default: {
        static uint32_t logged;
        if (!(logged & (1u << (tag & 31)))) {
            logged |= 1u << (tag & 31);
            port_log("arm7: no handler for channel %d (first word 0x%08x)", tag, (unsigned) data);
        }
        break;
    }
    }
    return 0;
}
