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
    uint8_t HVStatus();
    bool HVPower(bool on);
    bool HVTrigger();
    bool HVConnectData();
    void HVAbort();
    void AdvanceHV(unsigned us);
    void CheckHVIsolation() const;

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
    bool hvPresent = false, hvArmed = true, hvExternalPower = false, hvBadPOR = false;
    bool hvRailReady = true, hvWrongSocket = false, hvUnsafeLine = false, hvMissingAck = false;
    bool hvFault = false;
    bool hvPowered = false, hvConnected = false, hvData = false, hvWakeStuck = false;
    unsigned hvPulses = 0, hvHandshakes = 0, hvStart = 0, hvEnd = 0, hvDataAt = 0;
    char nvmVersion = '0';

private:
    void Decode(uint8_t byte);
    void Reply(uint8_t byte);
    void Store(uint16_t address, uint8_t value);
    void ResetTarget();
    void ApplyNvm(uint8_t command);
    void ClearTraffic();
    void Advance(unsigned ticks);
    void EndHVPulse(uint32_t time);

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
    uint32_t hvPowerAt = 0, hvOffAt = 0, hvWakeAt = 0, hvLowAt = 0;
};

#endif
