#ifndef TEST_UPDI_DEVICE_H
#define TEST_UPDI_DEVICE_H

#include <array>
#include <cstdint>
#include <deque>
#include <map>
#include <string>

class UPDIDevice {
public:
    explicit UPDIDevice(const std::string &name);
    ~UPDIDevice();
    void Attach();
    uint8_t Tick();
    bool High();
    void Drive(bool low);
    void BeginTiming();
    void EndTiming();
    void ServiceInterrupt();
    void StartInterruptTraffic(unsigned phase);
    void HVPower(bool enabled);
    void HVPump(bool enabled);
    void HVSelect(bool hv);
    void HVClamp(bool clamped);
    void AdvanceHV(unsigned us);

    std::array<uint8_t, 65536> memory;
    unsigned erases = 0, writes = 0, breaks = 0, frames = 0;
    bool locked = false, absent = false, badParity = false, badStop = false;
    bool busy = false, writeError = false, loseCommitAck = false, collide = false;
    unsigned extraIrqTicks = 0;
    unsigned maxTxLateness = 0;
    unsigned maxIrqWait = 0, pcReceived = 0, timerOverflows = 0;
    int skewPercent = 0;
    unsigned responseIdleBits = 2, interByteIdleBits = 0;
    bool timing = false, stalledClock = false;
    bool hvPresent = false, hvExternalPower = false, hvBadPOR = false, hvRailReady = true;
    bool hvUnsafeLine = false, hvWakeStuck = false;
    bool hvPowered = false, hvRouted = false, hvPumpOn = false, hvPulseHigh = false;
    unsigned hvVtgRiseUs = 0, hvPulseEdges = 0, hvPulses = 0, hvHandshakes = 0;
    uint32_t hvStart = 0, hvEnd = 0, hvWakeAt = 0, hvPowerAt = 0;
    uint32_t hvSwitchedAt = 0;
    char nvmVersion = '0';

private:
    void Decode(uint8_t byte);
    void Reply(uint8_t byte);
    void Store(uint16_t address, uint8_t value);
    void ResetTarget();
    void ApplyNvm(uint8_t command);
    void ClearTraffic();
    void Advance(unsigned ticks);
    int HVVoltage() const;

    struct Wave { unsigned start; uint16_t bits; };
    std::deque<Wave> rx;
    std::deque<unsigned> pendingPc;
    unsigned nextPc = 0, nextTimer = 0, pendingTimer = 0;
    std::map<uint16_t, uint8_t> pageBuffer;
    std::string sib, key;
    unsigned tick = 0, start = 0, txBit = 0, lastStartMs = 0;
    uint16_t tx = 0, pointer = 0, address = 0, flashBase, eepromSize;
    uint8_t lowAddress = 0, count = 0, opcode = 0, keyStatus = 0;
    uint8_t flashPage, eepromPage, userPage;
    unsigned repeat = 1;
    bool txLow = false, reset = false, active = false;
    bool synced = false, targetAck = true;
    bool hvAdapterSelected = false, hvWaking = false, hvHandshakeLow = false;
    bool hvPulseAccepted = false, hvOffBeforePower = false;
    bool hvClamped = true, hvReleasedInSelection = false;
    uint32_t hvOffAt = 0, hvLowAt = 0, hvPumpAt = 0;
};

#endif
