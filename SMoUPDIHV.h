#ifndef SMO_UPDI_HV_H
#define SMO_UPDI_HV_H

#include <stdint.h>

namespace SMoUPDIHV {
    bool Available();
    bool ApprovedSignature(const uint8_t *signature);
    uint8_t Activate();
    void Release();
#if defined(SMO_UPDI_HV_SIMULATION) || defined(SMO_HVPROG2_HARDWARE_TEST)
    uint32_t TimeUs();
#endif
}

#endif
