// ScratchMonkey BSD license. The separate HV adapter is modeled on the host.
#include <Arduino.h>
#include "SMoSafety.h"
#include "SMoUPDIHV.h"
#include "SMoXPROG.h"

#if defined(SMO_UPDI_HV_SIMULATION) && \
    (defined(__AVR__) || !defined(SMO_HOST_MOCK) || !defined(SMO_UPDI_SIMULATION))
#error SMO_UPDI_HV_SIMULATION requires the native UPDI mock environment
#endif

#ifdef SMO_UPDI_HV_SIMULATION

namespace {
constexpr uint8_t kSelectPin = 17; // MightyCore PC1, HV_PROG.10
constexpr uint16_t kPrepareUs = 10000;
constexpr uint16_t kPowerWindowUs = 6000;
constexpr uint16_t kPowerStableUs = 200;
constexpr uint16_t kPulseUs = 500;
constexpr uint16_t kRecoveryUs = 250;
constexpr uint16_t kDataSettleUs = 5000;
}

bool SMoUPDIHV::Available() { return true; }

bool SMoUPDIHV::ApprovedSignature(const uint8_t *signature)
{
    return signature[0] == 0x1e && signature[1] == 0x94 && signature[2] == 0x21;
}

uint8_t SMoUPDIHV::Activate()
{
    digitalWrite(kSelectPin, LOW);
    pinMode(kSelectPin, OUTPUT);
    if (!SMoWaitVoltage(false)) return XPRG_ERR_TIMEOUT;

    // Start the pump and let the contact select PROGRST with VTG off
    // and T1 still clamping PROGRST. PB0 remains released.
    digitalWrite(kSelectPin, HIGH);
    digitalWrite(SMO_HVENABLE, HIGH);
    delayMicroseconds(kPrepareUs);
    if (analogRead(SMO_AVCC) > SMO_VTG_LOW_ADC) return XPRG_ERR_TIMEOUT;

    const uint32_t started = mockUPDIHVMicros();
    analogWrite(SMO_SVCC, 255);
    uint32_t stableSince = started;
    bool stable = false;
    for (;;) {
        const uint32_t now = mockUPDIHVMicros();
        if (uint32_t(now - started) >= kPowerWindowUs) return XPRG_ERR_TIMEOUT;
        if (analogRead(SMO_AVCC) < SMO_VTG_HIGH_ADC) {
            stable = false;
        } else if (!stable) {
            stableSince = now;
            stable = true;
        } else if (uint32_t(now - stableSince) >= kPowerStableUs) {
            break;
        }
    }

    // PD2 controls both edges; the contact stays in the HV position.
    digitalWrite(SMO_HVRESET, LOW);
    delayMicroseconds(kPulseUs);
    digitalWrite(SMO_HVRESET, HIGH);
    // The series diode blocks as PROGRST falls. Allow the UPDI node to
    // discharge before putting the PB0 branch back on the target.
    delayMicroseconds(kRecoveryUs);
    digitalWrite(SMO_HVENABLE, LOW);
    digitalWrite(kSelectPin, LOW);
    delayMicroseconds(kDataSettleUs);
    return XPRG_ERR_OK;
}

void SMoUPDIHV::Release()
{
    digitalWrite(kSelectPin, LOW);
    pinMode(kSelectPin, INPUT);
}

#else

bool SMoUPDIHV::Available() { return false; }
bool SMoUPDIHV::ApprovedSignature(const uint8_t *) { return false; }
uint8_t SMoUPDIHV::Activate() { return XPRG_ERR_FAILED; }
void SMoUPDIHV::Release() {}

#endif
