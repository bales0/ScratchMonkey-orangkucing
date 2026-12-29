#ifndef SMO_UPDI_H
#define SMO_UPDI_H

#include <stdint.h>

namespace SMoUPDI {
    bool Available();
    uint8_t Enter(bool eraseToEnter, const uint8_t *hvSignature);
    uint8_t Leave();
    void Release();
    uint8_t SetParam(uint8_t parameter, uint16_t value);
    uint8_t Read(uint8_t type, uint32_t address, uint16_t count, uint8_t *data);
    uint8_t Write(uint8_t type, uint8_t flags, uint32_t address, uint16_t count, const uint8_t *data);
    uint8_t Erase(uint8_t type, uint32_t address);
}

#endif
