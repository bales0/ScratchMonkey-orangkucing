// ScratchMonkey BSD license. The separate HV adapter is modeled on the host.
#include <Arduino.h>
#include "SMoUPDIHV.h"
#include "SMoXPROG.h"

#if defined(SMO_UPDI_HV_SIMULATION) && \
    (defined(__AVR__) || !defined(SMO_HOST_MOCK) || !defined(SMO_UPDI_SIMULATION))
#error SMO_UPDI_HV_SIMULATION requires the native UPDI mock environment
#endif

#ifdef SMO_UPDI_HV_SIMULATION

namespace {
uint8_t WaitFor(uint8_t signal, uint16_t timeoutUs)
{
    const uint32_t started = mockUPDIHVMicros();
    do {
        const uint8_t status = mockUPDIHVStatus();
        if (status & SMO_UPDI_HV_FAULT) return XPRG_ERR_FAILED;
        if (status & signal) return XPRG_ERR_OK;
    } while (uint32_t(mockUPDIHVMicros() - started) < timeoutUs);
    return XPRG_ERR_TIMEOUT;
}
}

bool SMoUPDIHV::Available() { return true; }

bool SMoUPDIHV::ApprovedSignature(const uint8_t *signature)
{
    return signature[0] == 0x1e && signature[1] == 0x94 && signature[2] == 0x21;
}

uint8_t SMoUPDIHV::Activate()
{
    if (!(mockUPDIHVStatus() & SMO_UPDI_HV_ADAPTER) || !mockUPDIHVPower(false))
        return XPRG_ERR_FAILED;

    // The adapter verifies its own POR window, target socket and HV rail
    // before accepting the edge. The firmware does not drive the HV switch.
    uint8_t status = WaitFor(SMO_UPDI_HV_OFF, 20000);
    if (status != XPRG_ERR_OK) return status;
    if (!mockUPDIHVPower(true)) return XPRG_ERR_FAILED;
    status = WaitFor(SMO_UPDI_HV_READY, 6000);
    if (status != XPRG_ERR_OK) return status;
    if (!mockUPDIHVTrigger()) return XPRG_ERR_FAILED;

    // Completion represents a measured pulse on the target pin. The
    // adapter's one-shot limits the pulse even if this wait never runs.
    status = WaitFor(SMO_UPDI_HV_DONE, 1000);
    if (status != XPRG_ERR_OK) return status;
    status = WaitFor(SMO_UPDI_HV_SAFE, 1000);
    if (status != XPRG_ERR_OK) return status;
    return mockUPDIHVConnectData() ? XPRG_ERR_OK : XPRG_ERR_FAILED;
}

void SMoUPDIHV::Release() { mockUPDIHVAbort(); }

#else

bool SMoUPDIHV::Available() { return false; }
bool SMoUPDIHV::ApprovedSignature(const uint8_t *) { return false; }
uint8_t SMoUPDIHV::Activate() { return XPRG_ERR_FAILED; }
void SMoUPDIHV::Release() {}

#endif
