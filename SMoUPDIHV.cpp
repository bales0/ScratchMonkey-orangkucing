// ScratchMonkey BSD license.
#include <Arduino.h>
#include "SMoSafety.h"
#include "SMoTPI.h"
#include "SMoUPDIHV.h"
#include "SMoXPROG.h"
#if defined(__AVR__) && defined(SMO_HVPROG2_HARDWARE_TEST)
#include <util/atomic.h>
#endif

#if defined(SMO_UPDI_HV_SIMULATION) && \
    (defined(__AVR__) || !defined(SMO_HOST_MOCK) || !defined(SMO_UPDI_SIMULATION))
#error SMO_UPDI_HV_SIMULATION requires the native UPDI mock environment
#endif

#if defined(SMO_UPDI_HV_SIMULATION) || defined(SMO_HVPROG2_HARDWARE_TEST)

namespace {
constexpr uint8_t kSelectPin = 17; // MightyCore PC1, HV_PROG.10
constexpr uint16_t kPrepareUs = 10000;
constexpr uint16_t kPowerWindowUs = 6000;
constexpr uint16_t kPowerStableUs = 200;
constexpr uint16_t kPulseUs = 500;
constexpr uint16_t kRecoveryUs = 250;
constexpr uint16_t kDataSettleUs = 5000;

bool PulsePROGRST()
{
#ifdef SMO_UPDI_HV_SIMULATION
    digitalWrite(SMO_HVRESET, LOW);
    delayMicroseconds(kPulseUs);
    digitalWrite(SMO_HVRESET, HIGH);
    return true;
#else
    // Timer2 runs at F_CPU / 32. The shared compare ISR reclamps T1
    // independently of the foreground while interrupts can run.
    const uint32_t started = micros();
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        TCNT2 = 0;
        OCR2 = ((F_CPU / 1000UL) * kPulseUs + 16000UL) / 32000UL - 1;
        TIFR = _BV(OCF2);
        TIMSK |= _BV(OCIE2);
        PORTD &= ~_BV(PD2);
        TCCR2 = _BV(WGM21) | _BV(CS21) | _BV(CS20);
    }
    while (!(PORTD & _BV(PD2)) && uint32_t(micros() - started) < 750) {}
    const bool compared = PORTD & _BV(PD2);
    PORTD |= _BV(PD2);
    SMoStopClock();
    return compared;
#endif
}
}

bool SMoUPDIHV::Available() { return true; }

uint32_t SMoUPDIHV::TimeUs()
{
#ifdef SMO_UPDI_HV_SIMULATION
    return mockUPDIHVMicros();
#else
    return micros();
#endif
}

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
    SMoTPI::MarkHighVoltageUsed();
    digitalWrite(SMO_HVENABLE, HIGH);
    delayMicroseconds(kPrepareUs);
    if (analogRead(SMO_AVCC) > SMO_VTG_LOW_ADC) return XPRG_ERR_TIMEOUT;

    const uint32_t started = TimeUs();
    analogWrite(SMO_SVCC, 255);
    uint32_t stableSince = started;
    bool stable = false;
    for (;;) {
        const uint32_t now = TimeUs();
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
    const bool completed = PulsePROGRST();
    // The series diode blocks as PROGRST falls. Allow the UPDI node to
    // discharge before putting the PB0 branch back on the target.
    delayMicroseconds(kRecoveryUs);
    digitalWrite(SMO_HVENABLE, LOW);
    digitalWrite(kSelectPin, LOW);
    delayMicroseconds(kDataSettleUs);
    return completed ? XPRG_ERR_OK : XPRG_ERR_TIMEOUT;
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
