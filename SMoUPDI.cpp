// ScratchMonkey BSD license. UPDI opcodes and NVMCTRL programming sequences
// follow the Microchip ATtiny161x and ATmega4808/4809 data sheets.
#include <Arduino.h>
#include "SMoSafety.h"
#include "SMoUPDI.h"
#include "SMoUPDIHV.h"
#include "SMoXPROG.h"
#include <string.h>
#ifdef __AVR__
#include <avr/interrupt.h>
#endif

#if defined(SMO_UPDI_SIMULATION) && (defined(__AVR__) || !defined(SMO_HOST_MOCK) || \
    !defined(__AVR_ATmega32__) || F_CPU != 7372800L)
#error SMO_UPDI_SIMULATION requires the native mock Arduino environment for ATmega32 at 7.3728 MHz
#endif

bool SMoUPDI::Available()
{
#if defined(SMO_UPDI_SIMULATION) || defined(SMO_HVPROG2_XPROG)
    return true;
#else
    return false;
#endif
}

#if defined(__AVR_ATmega32__) && F_CPU == 7372800L && (defined(__AVR__) || defined(SMO_UPDI_SIMULATION))

namespace {
constexpr uint8_t kBit = 24; // Timer2 /8, 192 CPU clocks per bit at 38,400 baud
constexpr uint8_t kMaxLateness = 3;
constexpr uint8_t kMaxStartGap = 16;
constexpr uint16_t kStartTimeout = 5 * F_CPU / 8000;

constexpr uint8_t kSync = 0x55, kAck = 0x40;
constexpr uint8_t kLoad = 0x04, kStore = 0x44, kStorePointer = 0x69;
constexpr uint8_t kLoadNext = 0x24, kStoreNext = 0x64, kRepeat = 0xa0;
constexpr uint8_t kReadCS = 0x80, kWriteCS = 0xc0, kKey = 0xe0, kReadSIB = 0xe5;
constexpr uint8_t kControlA = 2, kControlB = 3, kKeyStatus = 7, kResetReq = 8, kSystemStatus = 11;
constexpr uint8_t kReset = 0x59, kLocked = 1, kNvmProg = 8;
constexpr uint8_t kSibLength = 16; // NVM v0 supports 128-bit SIB

constexpr uint16_t kNvm = 0x1000, kSignature = 0x1100, kFuses = 0x1280, kLock = 0x128a;
constexpr uint16_t kUser = 0x1300, kEeprom = 0x1400;
constexpr uint8_t kPageWrite = 1, kPageErase = 2, kPageEraseWrite = 3, kBufferClear = 4;
constexpr uint8_t kChipErase = 5, kEepromErase = 6, kFuseWrite = 7;

bool sOwnsTarget, sMega;
#if defined(SMO_UPDI_HV_SIMULATION) || defined(SMO_HVPROG2_XPROG)
bool sUsesHVAdapter;
#endif
uint8_t sError, sEepromPage;
uint16_t sFlashPage, sFlashStart, sEepromSize;
uint32_t sFlashEnd;
bool sNvmConfigured;

bool Fail(uint8_t reason)
{
    sError = reason;
    return false;
}

#ifdef SMO_UPDI_SIMULATION
uint8_t Tick() { return mockUPDITick(); }
bool High() { return mockUPDIHigh(); }
void Drive(bool low) { mockUPDIDrive(low); }
#else
inline __attribute__((always_inline)) uint8_t Tick() { return TCNT2; }
inline __attribute__((always_inline)) bool High() { return PINB & _BV(PB0); }
void Drive(bool low)
{
    // PORTB0 stays low. Switching direction implements open-drain TX.
    if (low) DDRB |= _BV(PB0);
    else DDRB &= uint8_t(~_BV(PB0));
}
#endif

// Time-critical GPIO reads and writes run with I clear. Each service point
// admits one pending ISR. The NOP after SEI and the CLI after RETI each use
// the AVR rule that one foreground instruction executes before another IRQ.
class InterruptWindow {
public:
#ifdef SMO_UPDI_SIMULATION
    InterruptWindow() { mockUPDIBeginTiming(); }
    ~InterruptWindow() { mockUPDIEndTiming(); }
    void Service() const { mockUPDIServiceInterrupt(); }
#else
    InterruptWindow() : saved(SREG) { cli(); }
    ~InterruptWindow() { SREG = saved; }
    __attribute__((always_inline)) void Service() const
    {
        if (saved & _BV(SREG_I)) asm volatile("sei\n\tnop\n\tcli" ::: "memory");
    }

private:
    const uint8_t saved;
#endif
};

inline __attribute__((always_inline)) bool WaitUntil(uint8_t deadline)
{
    // Even if Timer2 stops this wait must restore interrupts on exit.
    for (uint8_t polls = 96; polls; --polls) {
        const uint8_t late = uint8_t(Tick() - deadline);
        if (late < 128) return late <= kMaxLateness || Fail(XPRG_ERR_TIMEOUT);
    }
    return Fail(XPRG_ERR_TIMEOUT);
}

bool Send(uint8_t byte)
{
    // Start, eight LSB-first data bits, even parity, two stop bits.
    uint16_t frame = (uint16_t(byte) << 1) | 0x0c00;
    for (uint8_t bits = byte; bits; bits &= uint8_t(bits - 1)) frame ^= 0x0200;
    const InterruptWindow irq;
    uint8_t deadline = Tick() + 1;
    bool wasHigh = false;
    for (uint8_t i = 0; i < 12; ++i) {
        if (!WaitUntil(deadline)) return false;
        if (wasHigh && !High()) return Fail(XPRG_ERR_COLLISION);
        wasHigh = frame & 1;
        Drive(!wasHigh);
        irq.Service();
        frame >>= 1;
        deadline += kBit;
    }
    return WaitUntil(deadline) && (High() || Fail(XPRG_ERR_COLLISION));
}

bool FindStart(const InterruptWindow &irq, uint8_t lastHigh, uint8_t &edge)
{
    uint16_t elapsed = 0;
    // If a pending interrupt overlaps the falling edge, sample it between
    // the last observed high level and the first observed low level.
    for (uint16_t polls = kStartTimeout*8; polls; --polls) {
        const uint8_t now = Tick();
        const bool high = High();
        const uint8_t gap = uint8_t(now - lastHigh);
        elapsed += gap;
        if (gap > kMaxStartGap || elapsed >= kStartTimeout) break;
        if (!high) {
            edge = now - gap/2;
            return true;
        }
        lastHigh = now;
        irq.Service();
    }
    return Fail(XPRG_ERR_TIMEOUT);
}

bool ReceiveByte(const InterruptWindow &irq, uint8_t &lastHigh, uint8_t &byte, bool last)
{
    uint8_t edge;
    if (!FindStart(irq, lastHigh, edge)) return false;
    uint8_t sample = edge + kBit/2;
    if (!WaitUntil(sample)) return false;
    if (High()) return Fail(XPRG_ERR_FAILED);
    irq.Service();
    bool parity = false;
    byte = 0;
    for (uint8_t bit = 1; bit; bit <<= 1) {
        sample += kBit;
        if (!WaitUntil(sample)) return false;
        const bool high = High();
        irq.Service();
        if (high) {
            byte |= bit;
            parity = !parity;
        }
    }
    sample += kBit;
    if (!WaitUntil(sample)) return false;
    if (High() != parity) return Fail(XPRG_ERR_FAILED);
    irq.Service();
    sample += kBit;
    if (!WaitUntil(sample)) return false;
    if (!High()) return Fail(XPRG_ERR_FAILED);
    irq.Service();
    sample += kBit;
    if (!WaitUntil(sample)) return false;
    lastHigh = Tick();
    if (!High()) return Fail(XPRG_ERR_FAILED);
    // Re-arm immediately for contiguous bytes. When turning around to TX,
    // allow an idle bit beyond the estimated end of the second stop bit.
    if (!last) return true;
    irq.Service();
    return WaitUntil(sample + kBit + kBit/2);
}

bool Receive(uint8_t *data, uint16_t count)
{
    const InterruptWindow irq;
    uint8_t lastHigh = Tick();
    if (!High()) return Fail(XPRG_ERR_FAILED);
    for (uint16_t i = 0; i < count; ++i)
        if (!ReceiveByte(irq, lastHigh, data[i], i+1 == count)) return false;
    return true;
}

bool Instruction(uint8_t opcode)
{
    return Send(kSync) && Send(opcode);
}

bool Ack()
{
    uint8_t reply;
    return Receive(&reply, 1) && (reply == kAck || Fail(XPRG_ERR_FAILED));
}

bool LoadCS(uint8_t reg, uint8_t &value)
{
    return Instruction(kReadCS | reg) && Receive(&value, 1);
}

bool StoreCS(uint8_t reg, uint8_t value)
{
    return Instruction(kWriteCS | reg) && Send(value);
}

bool ResetTarget()
{
    return StoreCS(kResetReq, kReset) && StoreCS(kResetReq, 0);
}

bool Sib(uint8_t *data)
{
    return Instruction(kReadSIB) && Receive(data, kSibLength);
}

bool Key(const char *text, uint8_t mask)
{
    if (!Instruction(kKey)) return false;
    for (uint8_t i = 8; i; --i)
        if (!Send(text[i-1])) return false;
    uint8_t status;
    return LoadCS(kKeyStatus, status) && ((status & mask) || Fail(XPRG_ERR_FAILED));
}

bool SendAddress(uint16_t address)
{
    return Send(uint8_t(address)) && Send(address >> 8);
}

bool Load(uint16_t address, uint8_t &value)
{
    return Instruction(kLoad) && SendAddress(address) && Receive(&value, 1);
}

bool Store(uint16_t address, uint8_t value)
{
    return Instruction(kStore) && SendAddress(address) && Ack() && Send(value) && Ack();
}

bool TransferBlock(uint16_t address, uint16_t count, uint8_t *read, const uint8_t *write)
{
    if (!Instruction(kStorePointer) || !SendAddress(address) || !Ack()) return false;
    if (count > 1 && (!Instruction(kRepeat) || !Send(uint8_t(count-1)))) return false;
    if (!Instruction(read ? kLoadNext : kStoreNext)) return false;
    if (read) return Receive(read, count);
    for (uint16_t i = 0; i < count; ++i) {
        if (!Send(write[i]) || !Ack()) return false;
    }
    return true;
}

bool NvmReady()
{
    const uint32_t start = millis();
    do {
        uint8_t status;
        if (!Load(kNvm+2, status)) return false;
        if (status & 4) return Fail(XPRG_ERR_FAILED);
        if (!(status & 3)) return true;
    } while (uint32_t(millis() - start) < DEFAULTTIMEOUT);
    return Fail(XPRG_ERR_TIMEOUT);
}

bool NvmCommand(uint8_t command)
{
    return Store(kNvm, command) && NvmReady();
}

bool SetupGeometry(uint8_t *scratch, const uint8_t *hvSignature)
{
    if (!TransferBlock(kSignature, hvSignature ? 3 : 2, scratch, nullptr)) return false;
    if (hvSignature && memcmp(scratch, hvSignature, 3)) return Fail(XPRG_ERR_ILLEGAL_PARAM);
    const uint8_t density = scratch[1];
    if (scratch[0] != 0x1e || density < (sMega ? 0x93 : 0x91) ||
        density > (sMega ? 0x96 : 0x95)) return Fail(XPRG_ERR_ILLEGAL_PARAM);
    sFlashStart = sMega ? 0x4000 : 0x8000;
    sFlashEnd = uint32_t(sFlashStart) + (density == 0x96 ? 49152UL : 1024UL << (density-0x90));
    sFlashPage = density >= 0x95 ? 128 : 64;
    sEepromPage = sFlashPage / 2;
    sEepromSize = !sMega && density <= 0x93 ? (density == 0x91 ? 64 : 128) : 256;
    return true;
}

uint8_t Result(bool result)
{
    return result ? XPRG_ERR_OK : sError;
}

bool WaitStatus(uint8_t mask, uint8_t value)
{
    const uint32_t start = millis();
    do {
        uint8_t status;
        if (!LoadCS(kSystemStatus, status)) return false;
        if ((status & mask) == value) return true;
        if ((mask & kNvmProg) && (status & kLocked)) return Fail(XPRG_ERR_LOCKED);
    } while (uint32_t(millis() - start) < DEFAULTTIMEOUT);
    return Fail(XPRG_ERR_TIMEOUT);
}

bool Start(bool eraseToEnter, const uint8_t *hvSignature)
{
    const bool highVoltage = hvSignature != nullptr;
    // PB0 at HV_PROG.1 never connects to PROGRST on the LV adapter.
    sOwnsTarget = true;
    digitalWrite(SMO_HVENABLE, LOW);
    pinMode(SMO_HVENABLE, OUTPUT);
    digitalWrite(SMO_HVRESET, HIGH);
    pinMode(SMO_HVRESET, OUTPUT);
    Drive(false);
    PORTB &= uint8_t(~1);
    SMoStopClock();
    analogWrite(SMO_SVCC, 0);
    if (!highVoltage) {
        if (!SMoWaitVoltage(false)) return Fail(XPRG_ERR_TIMEOUT);
        analogWrite(SMO_SVCC, 255);
        if (!SMoWaitVoltage(true)) return Fail(XPRG_ERR_TIMEOUT);
    }
#if defined(SMO_UPDI_HV_SIMULATION) || defined(SMO_HVPROG2_XPROG)
    else {
        sUsesHVAdapter = true;
        const uint8_t activated = SMoUPDIHV::Activate();
        if (activated != XPRG_ERR_OK) return Fail(activated);
    }
#endif

    TCNT2 = 0;
    TCCR2 = _BV(CS21);
    if (!highVoltage) {
        delay(2); // target settle before looking for the external pull-up
        if (!High()) return Fail(XPRG_ERR_COLLISION);
        Drive(true);
        delay(2); // BREAK with a low interval longer than a character
        Drive(false);
        delayMicroseconds(60);
    }
#if defined(SMO_UPDI_HV_SIMULATION) || defined(SMO_HVPROG2_XPROG)
    else {
        // The falling edge releases UPDI reset. Four AVR clocks at
        // 7.3728 MHz leave PB0 low for about 0.54 us.
#ifdef SMO_UPDI_HV_SIMULATION
        Drive(true);
        delayMicroseconds(1);
        Drive(false);
#else
        {
            const InterruptWindow irq;
            asm volatile("sbi %0, %1\n\tnop\n\tnop\n\tcbi %0, %1"
                         :: "I" (_SFR_IO_ADDR(DDRB)), "I" (PB0) : "memory");
        }
#endif
        const uint32_t started = SMoUPDIHV::TimeUs();
        while (!High()) {
            if (uint32_t(SMoUPDIHV::TimeUs() - started) >= 250)
                return Fail(XPRG_ERR_TIMEOUT);
        }
    }
#endif

    // Hold off collision detection during the initial link setup, retain
    // target acknowledgements and enable the inter-byte delay for block reads.
    uint8_t *scratch = XPRG_Body+2;
    if (!StoreCS(kControlB, 8) || !StoreCS(kControlA, 0x80) || !Sib(scratch)) return false;
    sMega = !memcmp(scratch, "megaAVR", 7);
    if ((!sMega && memcmp(scratch, "tinyAVR", 7)) || memcmp(scratch + 8, "N:0", 3))
        return Fail(XPRG_ERR_ILLEGAL_PARAM);

    uint8_t status;
    if (!LoadCS(kSystemStatus, status)) return false;
    if (eraseToEnter) {
        // A one-shot permission from a new selection, consumed before entry.
        // Seeing an unlocked target after an earlier LOCKED result is a fault.
        if (!(status & kLocked)) return Fail(XPRG_ERR_ILLEGAL_PARAM);
        if (!Key("NVMErase", 8) || !ResetTarget() || !WaitStatus(kLocked, 0)) return false;
    } else if (status & kLocked) {
        return Fail(XPRG_ERR_LOCKED);
    }
    if (!Key("NVMProg ", 16) || !ResetTarget() || !WaitStatus(kNvmProg | kLocked, kNvmProg))
        return false;
    return SetupGeometry(scratch, hvSignature);
}

uint16_t PageSize(uint8_t type, uint32_t address, uint16_t count)
{
    const uint32_t end = address + count;
    switch (type) {
    case XPRG_MEM_TYPE_APPL:
    case XPRG_MEM_TYPE_BOOT:
        return address >= sFlashStart && end <= sFlashEnd ? sFlashPage : 0;
    case XPRG_MEM_TYPE_EEPROM:
        return address >= kEeprom && end <= uint32_t(kEeprom)+sEepromSize ? sEepromPage : 0;
    case XPRG_MEM_TYPE_USERSIG:
        return address >= kUser && end <= uint32_t(kUser)+sEepromPage ? sEepromPage : 0;
    default:
        return 0;
    }
}
}

void SMoUPDI::Release()
{
    if (!sOwnsTarget) return;
    digitalWrite(SMO_HVENABLE, LOW);
    digitalWrite(SMO_HVRESET, HIGH);
    SMoStopClock();
    Drive(false);
#if defined(SMO_UPDI_HV_SIMULATION) || defined(SMO_HVPROG2_XPROG)
    if (sUsesHVAdapter) SMoUPDIHV::Release();
    sUsesHVAdapter = false;
#endif
    analogWrite(SMO_SVCC, 0);
    sOwnsTarget = sNvmConfigured = false;
}

uint8_t SMoUPDI::Enter(bool eraseToEnter, const uint8_t *hvSignature)
{
    if (!Available() || (hvSignature && (!SMoUPDIHV::Available() || eraseToEnter)))
        return XPRG_ERR_FAILED;
    // Let the PC transmitter finish any queued reply before entering the bit
    // engine. USART RX and Timer0 can each run in a single interrupt slot.
    Serial.flush();
    if (Start(eraseToEnter, hvSignature)) return XPRG_ERR_OK;
    Release();
    return sError;
}

uint8_t SMoUPDI::Leave()
{
    if (sOwnsTarget) Serial.flush();
    const uint8_t result = sOwnsTarget ? Result(ResetTarget() && StoreCS(kControlB, 12)) : XPRG_ERR_OK;
    Release();
    return result;
}

uint8_t SMoUPDI::SetParam(uint8_t parameter, uint16_t value)
{
    switch (parameter) {
    case XPRG_PARAM_NVMCMD_ADDRX:
        if (value != kNvm) return XPRG_ERR_ILLEGAL_PARAM;
        sNvmConfigured = true;
        return XPRG_ERR_OK;
    case XPRG_PARAM_FLPAGESIZE:
        return value == sFlashPage ? XPRG_ERR_OK : XPRG_ERR_ILLEGAL_PARAM;
    case XPRG_PARAM_EEPPAGESIZE:
        return value == sEepromPage ? XPRG_ERR_OK : XPRG_ERR_ILLEGAL_PARAM;
    default:
        return XPRG_ERR_ILLEGAL_PARAM;
    }
}

uint8_t SMoUPDI::Read(uint8_t type, uint32_t address, uint16_t count, uint8_t *data)
{
    Serial.flush();
    if (type == XPRG_MEM_TYPE_SIB && !address && count == 32) {
        memset(data+kSibLength, 0, count-kSibLength);
        return Result(Sib(data));
    }
    if (type != XPRG_MEM_TYPE_DATA || address >= 0x10000UL || address+count > 0x10000UL)
        return XPRG_ERR_ILLEGAL_PARAM;
    return Result(TransferBlock(uint16_t(address), count, data, nullptr));
}

uint8_t SMoUPDI::Write(uint8_t type, uint8_t flags, uint32_t address, uint16_t count, const uint8_t *data)
{
    constexpr uint8_t kCommit = 1 << XPRG_MEM_WRITE_WRITE;
    constexpr uint8_t kErase = 1 << XPRG_MEM_WRITE_ERASE;
    if (!sNvmConfigured || address >= 0x10000UL || address+count > 0x10000UL ||
        (!flags && count != 1) || (flags && flags != kCommit && flags != (kCommit | kErase)))
        return XPRG_ERR_ILLEGAL_PARAM;
    Serial.flush();

    if (type == XPRG_MEM_TYPE_FUSE || type == XPRG_MEM_TYPE_LOCKBITS) {
        if (count != 1 || (flags & kErase) || (type == XPRG_MEM_TYPE_LOCKBITS ?
                address != kLock : address < kFuses || address > kFuses+8))
            return XPRG_ERR_ILLEGAL_PARAM;
        return Result(NvmReady() && Store(kNvm+8, uint8_t(address)) &&
            Store(kNvm+9, uint8_t(address >> 8)) && Store(kNvm+6, *data) && NvmCommand(kFuseWrite));
    }
    const uint16_t page = PageSize(type, address, count);
    if (!page || count > page-(address & (page-1))) return XPRG_ERR_ILLEGAL_PARAM;
    // EEPROM commits can erase only the byte locations loaded into the buffer.
    uint8_t command = type == XPRG_MEM_TYPE_EEPROM ? kPageEraseWrite : kPageWrite;
    if (flags & kErase) {
        if (type != XPRG_MEM_TYPE_EEPROM && (count != page || (address & (page-1))))
            return XPRG_ERR_ILLEGAL_PARAM;
        command = kPageEraseWrite;
    }
    if (type == XPRG_MEM_TYPE_USERSIG && !flags) {
        // A byte update in User Row is a page-level operation. Use the existing
        // command buffer after validation, preserving every other byte.
        const uint8_t value = *data;
        uint8_t *buffer = XPRG_Body+9;
        if (!TransferBlock(kUser, page, buffer, nullptr)) return sError;
        buffer[address-kUser] = value;
        return Result(NvmReady() && NvmCommand(kBufferClear) &&
            TransferBlock(kUser, page, nullptr, buffer) && NvmCommand(kPageEraseWrite));
    }
    if (type == XPRG_MEM_TYPE_USERSIG) {
        if (address != kUser || count != page) return XPRG_ERR_ILLEGAL_PARAM;
        command = kPageEraseWrite;
    }
    return Result(NvmReady() && NvmCommand(kBufferClear) &&
        TransferBlock(uint16_t(address), count, nullptr, data) && NvmCommand(command));
}

uint8_t SMoUPDI::Erase(uint8_t type, uint32_t address)
{
    if (!sNvmConfigured || address >= 0x10000UL) return XPRG_ERR_ILLEGAL_PARAM;
    Serial.flush();
    uint8_t memtype;
    switch (type) {
    case XPRG_ERASE_CHIP:
    case XPRG_ERASE_EEPROM:
        if (address) return XPRG_ERR_ILLEGAL_PARAM;
        return Result(NvmReady() && NvmCommand(type == XPRG_ERASE_CHIP ? kChipErase : kEepromErase));
    case XPRG_ERASE_APP_PAGE:
    case XPRG_ERASE_BOOT_PAGE: memtype = XPRG_MEM_TYPE_APPL; break;
    case XPRG_ERASE_EEPROM_PAGE: memtype = XPRG_MEM_TYPE_EEPROM; break;
    case XPRG_ERASE_USERSIG: memtype = XPRG_MEM_TYPE_USERSIG; break;
    default: return XPRG_ERR_ILLEGAL_PARAM;
    }
    const uint16_t page = PageSize(memtype, address, 1);
    if (!page || (address & (page-1))) return XPRG_ERR_ILLEGAL_PARAM;
    if (memtype == XPRG_MEM_TYPE_EEPROM) {
        uint8_t *buffer = XPRG_Body+9;
        memset(buffer, 0xff, page);
        return Result(NvmReady() && NvmCommand(kBufferClear) &&
            TransferBlock(uint16_t(address), page, nullptr, buffer) && NvmCommand(kPageEraseWrite));
    }
    return Result(NvmReady() && NvmCommand(kBufferClear) &&
        Store(uint16_t(address), 0xff) && NvmCommand(kPageErase));
}

#else

void SMoUPDI::Release() {}
uint8_t SMoUPDI::Enter(bool, const uint8_t *) { return XPRG_ERR_FAILED; }
uint8_t SMoUPDI::Leave() { return XPRG_ERR_FAILED; }
uint8_t SMoUPDI::SetParam(uint8_t, uint16_t) { return XPRG_ERR_FAILED; }
uint8_t SMoUPDI::Read(uint8_t, uint32_t, uint16_t, uint8_t *) { return XPRG_ERR_FAILED; }
uint8_t SMoUPDI::Write(uint8_t, uint8_t, uint32_t, uint16_t, const uint8_t *) { return XPRG_ERR_FAILED; }
uint8_t SMoUPDI::Erase(uint8_t, uint32_t) { return XPRG_ERR_FAILED; }

#endif
