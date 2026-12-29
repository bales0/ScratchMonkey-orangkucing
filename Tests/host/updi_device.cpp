#include "updi_device.h"
#include <Arduino.h>
#include "SMoConfig.h"
#include <algorithm>
#include <stdexcept>

namespace {
UPDIDevice *device;
constexpr unsigned kBit = 24;
constexpr unsigned kPrecision = 100;
constexpr unsigned kUARTCharacter = 80; // Timer2 /8, 115200 baud 8N1
constexpr unsigned kTimerOverflow = 2048; // Timer0 /64

void Require(bool condition, const char *why)
{
    if (!condition) throw std::runtime_error(why);
}

uint8_t Parity(uint8_t byte)
{
    uint8_t parity = 0;
    for (unsigned i = 0; i < 8; ++i) parity ^= (byte >> i) & 1;
    return parity;
}
}

uint8_t mockUPDITick() { return device->Tick(); }
bool mockUPDIHigh() { return !device || device->High(); }
void mockUPDIBeginTiming() { device->BeginTiming(); }
void mockUPDIEndTiming() { device->EndTiming(); }
void mockUPDIServiceInterrupt() { device->ServiceInterrupt(); }
uint32_t mockUPDIHVMicros()
{
    if (device) device->AdvanceHV(10);
    else mockMicroseconds += 10;
    return mockMicroseconds;
}
void mockUPDIDrive(bool low)
{
    DDRB = (uint8_t(DDRB) & 0xfeU) | unsigned(low);
    if (device) device->Drive(low);
}

UPDIDevice::UPDIDevice(const std::string &name)
{
    const bool mega = name.find("mega0") != std::string::npos;
    const bool tiny0 = name.find("tiny0") != std::string::npos;
    locked = name.find("locked") != std::string::npos;
    loseCommitAck = name.find("lost_ack") != std::string::npos;
    if (name.find("nvm2") != std::string::npos) nvmVersion = '2';
    hvAdapterSelected = name.rfind("updi-hv-", 0) == 0;
    hvPresent = hvAdapterSelected && name.find("missing") == std::string::npos;
    flashBase = mega ? 0x4000 : 0x8000;
    flashPage = mega ? 128 : 64;
    eepromPage = flashPage / 2;
    userPage = mega ? 64 : 32;
    eepromSize = tiny0 ? 64 : 256;
    sib = mega ? "megaAVR N:0D:0  " : "tinyAVR N:0D:0  ";
    memory.fill(0xff);
    memory[0x1100] = 0x1e;
    memory[0x1101] = mega ? 0x96 : (tiny0 ? 0x91 : 0x94);
    memory[0x1102] = mega ? 0x51 : (tiny0 ? 0x23 : 0x21);
    memory[0x1285] = 0xf6;
    memory[0x1288] = 0;
    memory[0x128a] = 0xc5;
}

UPDIDevice::~UPDIDevice()
{
    if (device != this) return;
    if (hvAdapterSelected) {
        mockPinWriteHook = {};
        mockAnalogReadHook = {};
    }
    device = nullptr;
}

void UPDIDevice::Attach()
{
    device = this;
    if (!hvAdapterSelected) return;
    mockPinWriteHook = [this](int pin, int value) {
        if (pin == 10) HVClamp(value == HIGH); // PD2 drives the PROGRST clamp
        if (pin == 11) HVPump(value == HIGH); // PD3 enables MAX662A
        if (pin == 13) HVPower(value == 255); // PD5 drives the VTG buffer
        if (pin == 17) HVSelect(value == HIGH); // PC1 selects PROGRST or PB0
    };
    mockAnalogReadHook = [this](int pin) {
        Require(pin == 31, "UPDI HV sampled a pin other than PA7/VTG");
        return HVVoltage();
    };
}

int UPDIDevice::HVVoltage() const
{
    if (hvExternalPower) return 820;
    return hvPowered && uint32_t(mockMicroseconds - hvPowerAt) >= hvVtgRiseUs ? 820 : 0;
}

void UPDIDevice::AdvanceHV(unsigned us)
{
    mockMicroseconds += us; // This circuit has no one-shot to clear a held GPIO.
}

void UPDIDevice::HVPower(bool enabled)
{
    if (enabled == hvPowered) return;
    hvPowered = enabled;
    if (enabled) {
        hvPowerAt = mockMicroseconds;
        hvOffBeforePower = !hvExternalPower && uint32_t(hvPowerAt - hvOffAt) >= 300;
    } else {
        hvOffAt = mockMicroseconds;
        hvWaking = hvHandshakeLow = hvPulseAccepted = false;
        ClearTraffic();
    }
}

void UPDIDevice::HVPump(bool enabled)
{
    if (enabled == hvPumpOn) return;
    Require(hvClamped, "UPDI HV switched MAX662A with PROGRST released");
    hvPumpOn = enabled;
    if (enabled) hvPumpAt = mockMicroseconds;
}

void UPDIDevice::HVSelect(bool hv)
{
    if (hv == hvRouted) return;
    Require(hvClamped && !txLow && !(uint8_t(DDRB) & 1),
            "UPDI HV moved the contact with PROGRST released or PB0 driving");
    if (hv) {
        Require(!hvPowered, "UPDI HV selected PROGRST after VTG was switched on");
        hvReleasedInSelection = false;
    } else {
        Require(!hvPumpOn, "UPDI HV returned to data with MAX662A still enabled");
        Require(!hvReleasedInSelection || uint32_t(mockMicroseconds - hvEnd) >= 250,
                "UPDI HV returned to data before UPDI had time to discharge");
    }
    hvRouted = hv;
    hvSwitchedAt = mockMicroseconds;
}

void UPDIDevice::HVClamp(bool clamped)
{
    if (clamped == hvClamped) return;
    hvClamped = clamped;
    if (!clamped) {
        Require(hvPowered && hvRouted && hvPumpOn && !txLow && !(uint8_t(DDRB) & 1),
                "UPDI HV released PROGRST before power and isolation were set up");
        Require(uint32_t(mockMicroseconds - hvSwitchedAt) >= 1250 &&
                uint32_t(mockMicroseconds - hvPumpAt) >= 1000,
                "UPDI HV released PROGRST before the contact or pump settled");
        hvReleasedInSelection = true;
        ++hvPulseEdges;
        hvPulseHigh = hvPresent && hvRailReady;
        if (hvPulseHigh) ++hvPulses;
        hvStart = mockMicroseconds;
        hvPulseAccepted = hvPulseHigh && !hvBadPOR && hvOffBeforePower &&
            uint32_t(hvStart - hvPowerAt) >= hvVtgRiseUs + 200 &&
            uint32_t(hvStart - hvPowerAt) < 6000;
    } else {
        hvPulseHigh = false;
        hvEnd = mockMicroseconds;
        const uint32_t width = hvEnd - hvStart;
        hvPulseAccepted = hvPulseAccepted && width >= 100 && width <= 1000;
    }
}

uint8_t UPDIDevice::Tick()
{
    if (!stalledClock) Advance(1);
    return uint8_t(tick);
}

void UPDIDevice::StartInterruptTraffic(unsigned phase)
{
    nextPc = tick + 1 + phase % kUARTCharacter;
    nextTimer = tick + 1 + (phase * 41) % kTimerOverflow;
}

void UPDIDevice::Advance(unsigned ticks)
{
    tick += ticks;
    while (nextPc && nextPc <= tick) {
        Require(pendingPc.size() < 2, "simulated PC USART RX FIFO overflow");
        pendingPc.push_back(nextPc);
        nextPc += kUARTCharacter;
    }
    if (nextTimer && nextTimer <= tick) {
        Require(!pendingTimer, "simulated Timer0 lost overflow");
        pendingTimer = nextTimer;
        nextTimer += kTimerOverflow;
    }
}

void UPDIDevice::BeginTiming()
{
    Require(!timing, "nested UPDI timing window");
    timing = true;
}

void UPDIDevice::EndTiming()
{
    timing = false;
    while (pendingTimer || !pendingPc.empty()) ServiceInterrupt();
}

void UPDIDevice::ServiceInterrupt()
{
    if (timing && !stalledClock) Advance(2); // foreground part of a polling iteration
    if (extraIrqTicks) {
        Advance(extraIrqTicks);
        extraIrqTicks = 0;
    } else if (pendingTimer) {
        maxIrqWait = std::max(maxIrqWait, tick-pendingTimer);
        pendingTimer = 0;
        ++timerOverflows;
        Advance(13); // 97 AVR clocks rounded up to Timer2 ticks
    } else if (!pendingPc.empty()) {
        maxIrqWait = std::max(maxIrqWait, tick-pendingPc.front());
        pendingPc.pop_front();
        ++pcReceived;
        Advance(10); // 77 AVR clocks rounded up to Timer2 ticks
    }
}

bool UPDIDevice::High()
{
    if (hvAdapterSelected && hvPowered && hvUnsafeLine) return false;
    if (hvWaking && (hvWakeStuck || uint32_t(mockMicroseconds-hvWakeAt) < 40)) return false;
    if (txLow || collide) return false;
    const unsigned now = tick*kPrecision;
    const unsigned bit = kBit*(int(kPrecision) + skewPercent);
    while (!rx.empty() && now >= rx.front().start + 12*bit) rx.pop_front();
    return rx.empty() || now < rx.front().start ||
        (rx.front().bits >> ((now-rx.front().start)/bit) & 1);
}

void UPDIDevice::ClearTraffic()
{
    rx.clear();
    count = 0;
    repeat = 1;
    synced = false;
    keyStatus = 0;
    active = false;
    targetAck = true;
}

void UPDIDevice::Drive(bool low)
{
    txLow = low;
    if (!mockTCCR2) {
        txBit = 0;
        rx.clear();
        return;
    }
    if (hvAdapterSelected) {
        Require(!hvRouted || !low, "UPDI data driven with the HV contact selected");
        if (!hvPulseAccepted || !hvPowered || hvPulseHigh) return;
    }
    if (hvAdapterSelected && !hvWaking) {
        Require(!low || uint32_t(mockMicroseconds - hvSwitchedAt) >= 1000,
                "UPDI data driven before the contact returned to PB0");
        if (low) {
            hvHandshakeLow = true;
            hvLowAt = mockMicroseconds;
        } else if (hvHandshakeLow) {
            Require(uint32_t(mockMicroseconds-hvLowAt) >= 1, "UPDI HV wake low too short");
            hvHandshakeLow = false;
            hvWaking = true;
            hvWakeAt = mockMicroseconds;
            ++hvHandshakes;
            ClearTraffic();
        }
        return;
    }
    // The initial BREAK spans a mock delay() without reading the bit timer.
    if (!low && txBit && mockTime-lastStartMs >= 2 && tick == start) {
        txBit = 0;
        ++breaks;
        ClearTraffic();
        return;
    }
    if (!txBit) {
        if (!low) return;
        start = tick;
        lastStartMs = mockTime;
        tx = 0;
    }
    const unsigned ideal = start + kBit*txBit;
    Require(tick >= ideal && tick-ideal <= 3, "UPDI TX bit timing outside window");
    maxTxLateness = std::max(maxTxLateness, tick-ideal);
    if (!low) tx |= 1U << txBit;
    if (++txBit < 12) return;
    txBit = 0;
    ++frames;
    const uint8_t byte = tx >> 1;
    Require((tx & 0xc01) == 0xc00, "UPDI TX start/stop bits");
    Require((tx >> 9 & 1) == Parity(byte), "UPDI TX parity");
    if (!absent) Decode(byte);
}

void UPDIDevice::Reply(uint8_t byte)
{
    uint16_t bits = uint16_t(byte) << 1 | uint16_t(Parity(byte)) << 9 | 0xc00;
    if (badParity) {
        bits ^= 0x200;
        badParity = false;
    }
    if (badStop) {
        bits &= ~0x800;
        badStop = false;
    }
    // Drive() has just begun the host's second stop bit. Model the direction
    // change and vary both the target bit clock and the gap between bytes.
    const unsigned bit = kBit*(int(kPrecision) + skewPercent);
    const unsigned next = (tick + kBit*(1 + responseIdleBits))*kPrecision;
    const unsigned startAt = rx.empty() ? next :
        std::max(next, rx.back().start + (12 + interByteIdleBits)*bit);
    rx.push_back({startAt, bits});
}

void UPDIDevice::ResetTarget()
{
    if (keyStatus & 8) {
        ++erases;
        locked = false;
        std::fill(memory.begin()+flashBase, memory.end(), 0xff);
        std::fill_n(memory.begin()+0x1400, eepromSize, 0xff);
        memory[0x128a] = 0xc5;
        if (loseCommitAck) absent = true;
    }
    active = !locked && (keyStatus & 16);
    keyStatus = 0;
    pageBuffer.clear();
}

void UPDIDevice::ApplyNvm(uint8_t command)
{
    if (command == 4) {
        pageBuffer.clear();
    } else if (command == 5 || command == 6) {
        ++erases;
        if (command == 5) std::fill(memory.begin()+flashBase, memory.end(), 0xff);
        std::fill_n(memory.begin()+0x1400, eepromSize, 0xff);
        if (loseCommitAck) targetAck = false;
    } else if (command == 7) {
        const uint16_t fuse = memory[0x1008] | memory[0x1009] << 8;
        memory[fuse] = memory[0x1006];
        ++writes;
    } else {
        Require(!pageBuffer.empty(), "UPDI NVM commit missing page");
        const uint16_t first = pageBuffer.begin()->first;
        const bool eeprom = first >= 0x1400 && first < 0x1400+eepromSize;
        const unsigned page = first >= flashBase ? flashPage : (eeprom ? eepromPage : userPage);
        if (command == 2 || (command == 3 && !eeprom)) {
            std::fill_n(memory.begin()+(first & ~(page-1)), page, 0xff);
            ++erases;
        }
        if (command == 1 || command == 3) {
            for (const auto &entry : pageBuffer) {
                if (eeprom && command == 3) memory[entry.first] = 0xff;
                memory[entry.first] &= entry.second;
            }
            ++writes;
        }
        pageBuffer.clear();
    }
}

void UPDIDevice::Store(uint16_t where, uint8_t value)
{
    Require(active, "UPDI write without programming mode");
    if (where == 0x1000) ApplyNvm(value);
    else if (where >= 0x1300) pageBuffer[where] = value;
    else memory[where] = value;
}

void UPDIDevice::Decode(uint8_t byte)
{
    if (count) {
        switch (opcode) {
        case 0x04:
        case 0x44:
        case 0x69:
            if (count == (opcode == 0x44 ? 3 : 2)) lowAddress = byte;
            else if (opcode != 0x44 || count == 2) {
                address = lowAddress | uint16_t(byte) << 8;
                if (opcode == 0x69) pointer = address;
                if (opcode == 0x04)
                    Reply(address == 0x1002 ? (busy ? 3 : (writeError ? 4 : 0)) : memory[address]);
                else Reply(0x40);
            } else {
                Store(address, byte);
                if (targetAck) Reply(0x40);
            }
            break;
        case 0x64:
            Store(pointer++, byte);
            Reply(0x40);
            if (--repeat) return;
            repeat = 1;
            break;
        case 0xa0:
            repeat = unsigned(byte)+1;
            break;
        case 0xe0:
            key.insert(key.begin(), char(byte));
            if (count == 1) {
                if (key == "NVMProg ") keyStatus |= 16;
                else if (key == "NVMErase") keyStatus |= 8;
                else Require(false, "unknown UPDI key");
            }
            break;
        case 0xc8:
            if (byte == 0x59) reset = true;
            else {
                Require(!byte && reset, "UPDI reset sequence");
                reset = false;
                ResetTarget();
            }
            break;
        case 0xc2:
            Require(byte == 0x80, "UPDI guard and response signature configuration");
            break;
        case 0xc3:
            Require(byte == 8 || byte == 12, "UPDI CTRLB value");
            break;
        }
        --count;
        return;
    }
    if (!synced) {
        Require(byte == 0x55, "UPDI instruction missing SYNC");
        synced = true;
        return;
    }
    opcode = byte;
    synced = false;
    switch (opcode) {
    case 0x04: case 0x69: count = 2; break;
    case 0x44: count = 3; break;
    case 0x64: case 0xa0: case 0xc2: case 0xc3: case 0xc8: count = 1; break;
    case 0x87: Reply(keyStatus); break;
    case 0x8b: Reply(locked ? 1 : (active ? 8 : 0)); break;
    case 0xe0: key.clear(); count = 8; break;
    case 0xe5:
        sib[10] = nvmVersion;
        for (char c : sib) Reply(uint8_t(c));
        break;
    case 0x24:
        Require(active, "UPDI read without programming mode");
        for (; repeat; --repeat) Reply(memory[pointer++]);
        repeat = 1;
        break;
    default: Require(false, "unexpected UPDI opcode");
    }
}
