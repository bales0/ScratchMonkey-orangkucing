#ifndef SMO_UPDI_HV_H
#define SMO_UPDI_HV_H

#include <stdint.h>

namespace SMoUPDIHV {
    bool Available();
    uint8_t Activate();
    void Release();
#if defined(SMO_UPDI_HV_SIMULATION) || defined(SMO_HVPROG2_XPROG)
    uint32_t TimeUs();
#endif
}

#endif
