// -*- mode: c++; tab-width: 4; indent-tabs-mode: nil -*-
//
// ScratchMonkey 0.1        - STK500v2 compatible programmer for Arduino
//
// File: SMoXPROG.cpp       - XPROG for TPI and PDI 
//

// This part of ScratchMonkey is written by Hisashi Ito <info at mewpro.cc> (c) 2015
// in order to support HVprog2, an STK500 clone open hardware that you can buy or make.
// http://mewpro.cc/2016/01/20/how-to-use-hvprog2/
//
// Derived from source codes of LUFA AVRISP mkII clone, avrdude, USBasp
// and ATtiny4_5_9_10_20_40Programmer.ino

// The same license as main part applies.

#include <Arduino.h>
#include "SMoCommand.h"
#include "SMoGeneral.h"
#include "SMoXPROG.h"
#include "SMoPDI.h"
#include "SMoTPI.h"
#include "SMoUPDI.h"
#include "SMoUPDIHV.h"
#include "SMoSession.h"
#include <string.h>

static constexpr SMoXPROG::param_t kDefaultParams = {0, 0, 0x33, 0x32, 0};
SMoXPROG::param_t SMoXPROG::XPRGParam = kDefaultParams;

enum class XprogState : uint8_t { Idle, Selected, Active };
static XprogState sState;
static const uint8_t kUnselected = 0xff;
static uint8_t sMode = kUnselected;
static uint8_t sResetMode = kUnselected;
static uint32_t sConfiguredAt;
static bool sEraseToEnter;
static uint8_t sExpectedHVSignature[3];

static uint16_t ReadBE16(const uint8_t *bytes)
{
    return uint16_t(bytes[0]) << 8 | bytes[1];
}

static uint32_t ReadBE32(const uint8_t *bytes)
{
    return uint32_t(bytes[0]) << 24 | uint32_t(bytes[1]) << 16 | ReadBE16(bytes+2);
}

static bool ValidPDIRequest(uint8_t command)
{
    // At this point PDI is active and the address of the NVM controller is known.
    switch (command) {
    case XPRG_CMD_ERASE:
        return SMoCommand::gSize == 7 &&
            XPRG_Body[1] >= XPRG_ERASE_CHIP && XPRG_Body[1] <= XPRG_ERASE_USERSIG;
    case XPRG_CMD_CRC:
        return SMoCommand::gSize == 3 && XPRG_Body[1] >= XPRG_CRC_APP && XPRG_Body[1] <= XPRG_CRC_FLASH;
    case XPRG_CMD_WRITE_MEM: {
        if (SMoCommand::gSize < 10) return false;
        const uint16_t size = ReadBE16(XPRG_Body+7);
        const uint8_t type = XPRG_Body[1], flags = XPRG_Body[2];
        if (!size || size > 256 || SMoCommand::gSize != size + 10 || (flags & ~3) ||
            type < XPRG_MEM_TYPE_APPL || type > XPRG_MEM_TYPE_USERSIG) return false;
        const uint32_t address = ReadBE32(XPRG_Body+3);
        if (address > UINT32_MAX-size) return false;
        if (type == XPRG_MEM_TYPE_FUSE || type == XPRG_MEM_TYPE_LOCKBITS)
            return size == 1;
        if (type != XPRG_MEM_TYPE_EEPROM && address & 1) return false;
        const uint16_t pageSize = type == XPRG_MEM_TYPE_EEPROM ?
            SMoXPROG::XPRGParam.EEPageSize : SMoXPROG::XPRGParam.FlashPageSize;
        if (!pageSize) return false;
        if (!(flags & (1 << XPRG_MEM_WRITE_WRITE))) {
            // Reserve enough room for a final fragment. Flash fragments must
            // end on an even address to avoid padding the continuation.
            const uint16_t left = pageSize-(address & (pageSize-1));
            return flags == 0 && size < left &&
                (type == XPRG_MEM_TYPE_EEPROM || !(size & 1));
        }
        // Account for the one-byte Flash padding at the end of an odd write.
        return type == XPRG_MEM_TYPE_EEPROM || !(size & 1) || address + size < UINT32_MAX;
    }
    case XPRG_CMD_READ_MEM: {
        if (SMoCommand::gSize != 9) return false;
        const uint16_t size = ReadBE16(XPRG_Body+6);
        const uint32_t address = ReadBE32(XPRG_Body+2);
        return size && size <= 256 && address <= UINT32_MAX-size &&
            XPRG_Body[1] >= XPRG_MEM_TYPE_APPL && XPRG_Body[1] <= XPRG_MEM_TYPE_FACTORY_CALIBRATION;
    }
    default:
        return false;
    }
}

static bool ValidTPIRequest(uint8_t command)
{
    switch (command) {
    case XPRG_CMD_READ_MEM: {
        if (SMoCommand::gSize != 9) return false;
        const uint16_t size = ReadBE16(XPRG_Body+6);
        const uint32_t address = ReadBE32(XPRG_Body+2);
        return size && size <= 256 && address + uint32_t(size) <= 0x10000UL &&
            address < 0x10000UL && XPRG_Body[1] >= XPRG_MEM_TYPE_APPL &&
            XPRG_Body[1] <= XPRG_MEM_TYPE_FACTORY_CALIBRATION;
    }
    case XPRG_CMD_WRITE_MEM: {
        if (SMoCommand::gSize < 10) return false;
        const uint16_t size = ReadBE16(XPRG_Body+7);
        const uint32_t address = ReadBE32(XPRG_Body+3);
        const uint8_t type = XPRG_Body[1];
        return size && size <= 256 && SMoCommand::gSize == size + 10 &&
            address < 0x10000UL && address + size <= 0x10000UL && !(address & 1) &&
            !(XPRG_Body[2] & ~(1 << XPRG_MEM_WRITE_WRITE)) &&
            (type == XPRG_MEM_TYPE_APPL ||
             (size == 1 && (type == XPRG_MEM_TYPE_FUSE || type == XPRG_MEM_TYPE_LOCKBITS)));
    }
    case XPRG_CMD_ERASE:
        return SMoCommand::gSize == 7 && !XPRG_Body[2] && !XPRG_Body[3] &&
            (XPRG_Body[1] == XPRG_ERASE_CHIP || XPRG_Body[1] == XPRG_ERASE_CONFIG);
    default:
        return false;
    }
}

static uint8_t SetPDIParam(uint8_t param)
{
    if (SMoPDI::PagePending()) return XPRG_ERR_ILLEGAL_PARAM;
    switch (param) {
    case XPRG_PARAM_NVMBASE: {
        if (SMoCommand::gSize != 7) break;
        const uint32_t base = ReadBE32(XPRG_Body+2);
        if (!base || base > UINT32_MAX-0x10) break;
        SMoXPROG::XPRGParam.NVMBase = base;
        return XPRG_ERR_OK;
    }
    case XPRG_PARAM_EEPPAGESIZE:
    case XPRG_PARAM_FLPAGESIZE: {
        if (SMoCommand::gSize != 5) break;
        const uint16_t size = ReadBE16(XPRG_Body+2);
        if (size < 2 || size > 512 || (size & (size-1))) break;
        if (param == XPRG_PARAM_EEPPAGESIZE) SMoXPROG::XPRGParam.EEPageSize = size;
        else SMoXPROG::XPRGParam.FlashPageSize = size;
        return XPRG_ERR_OK;
    }
    }
    return XPRG_ERR_ILLEGAL_PARAM;
}

static uint8_t SetParam()
{
    if (SMoCommand::gSize < 3) return XPRG_ERR_ILLEGAL_PARAM;
    const uint8_t param = XPRG_Body[1];
    if (sState == XprogState::Active) {
        if (sMode == XPRG_MODE_PDI) return SetPDIParam(param);
        if (sMode == XPRG_MODE_UPDI) {
            if (SMoCommand::gSize != 5) return XPRG_ERR_ILLEGAL_PARAM;
            return SMoUPDI::SetParam(param, ReadBE16(XPRG_Body+2));
        }
        if (SMoCommand::gSize != 4 || XPRG_Body[2] >= 64) return XPRG_ERR_ILLEGAL_PARAM;
        if (param == XPRG_PARAM_NVMCMD_REG) SMoXPROG::XPRGParam.NVMCMD = XPRG_Body[2];
        else if (param == XPRG_PARAM_NVMCSR_REG) SMoXPROG::XPRGParam.NVMCSR = XPRG_Body[2];
        else return XPRG_ERR_ILLEGAL_PARAM;
        return XPRG_ERR_OK;
    }
    if (sState != XprogState::Selected) return XPRG_ERR_ILLEGAL_PARAM;
    if (sMode == XPRG_MODE_UPDI && param == SMO_XPRG_PARAM_HVUPDI_SIGNATURE) {
        if (SMoCommand::gSize != 6 || sResetMode != SMO_XPRG_RESET_HV ||
            !SMoUPDIHV::Available() || XPRG_Body[2] != 0x1e)
            return XPRG_ERR_ILLEGAL_PARAM;
        memcpy(sExpectedHVSignature, XPRG_Body+2, sizeof(sExpectedHVSignature));
        sConfiguredAt = millis();
        return XPRG_ERR_OK;
    }
    if (SMoCommand::gSize != 4) return XPRG_ERR_ILLEGAL_PARAM;

    const uint8_t value = XPRG_Body[2];
    if (sMode == XPRG_MODE_UPDI && param == XPRG_PARAM_CHIP_ERASE_TO_ENTER) {
        if (value > 1 || (value && (!SMoUPDI::Available() || sResetMode != SMO_XPRG_RESET_LV)))
            return XPRG_ERR_ILLEGAL_PARAM;
        sEraseToEnter = value != 0;
        sConfiguredAt = millis();
        return XPRG_ERR_OK;
    }

    if ((sMode == XPRG_MODE_TPI && param == SMO_XPRG_PARAM_TPI_RESET) ||
        (sMode == XPRG_MODE_UPDI && param == XPRG_PARAM_12V_UPDI_ACTIVATION)) {
        if (value > SMO_XPRG_RESET_HV || (sResetMode != kUnselected && value != sResetMode))
            return XPRG_ERR_ILLEGAL_PARAM;
        sResetMode = value;
        sConfiguredAt = millis();
        return XPRG_ERR_OK;
    }
    return XPRG_ERR_ILLEGAL_PARAM;
}

static void Respond(uint8_t command, uint8_t status)
{
    XPRG_Body[1] = status;
    SMoCommand::SendResponse(command, 3);
}

static void FinishUPDI(uint8_t command, uint8_t status, uint16_t dataLength = 0)
{
    if (status != XPRG_ERR_OK) {
        SMoUPDI::Release();
        SMoXPROG::ResetSession();
        dataLength = 0;
    } else {
        sConfiguredAt = millis();
    }
    XPRG_Body[1] = status;
    SMoCommand::SendResponse(command, dataLength+3);
}

static void UPDIRequest(uint8_t command)
{
    uint8_t status = XPRG_ERR_ILLEGAL_PARAM;
    uint16_t count = 0;
    switch (command) {
    case XPRG_CMD_READ_MEM:
        if (SMoCommand::gSize == 9) {
            count = ReadBE16(XPRG_Body+6);
            if (count && count <= 256)
                status = SMoUPDI::Read(XPRG_Body[1], ReadBE32(XPRG_Body+2), count, XPRG_Body+2);
        }
        break;
    case XPRG_CMD_WRITE_MEM:
        if (SMoCommand::gSize >= 10) {
            const uint16_t size = ReadBE16(XPRG_Body+7);
            if (size && size <= 256 && SMoCommand::gSize == size + 10)
                status = SMoUPDI::Write(XPRG_Body[1], XPRG_Body[2], ReadBE32(XPRG_Body+3), size, XPRG_Body+9);
        }
        break;
    case XPRG_CMD_ERASE:
        if (SMoCommand::gSize == 7)
            status = SMoUPDI::Erase(XPRG_Body[1], ReadBE32(XPRG_Body+2));
        break;
    }
    FinishUPDI(command, status, count);
}

void SMoXPROG::XPROG()
{
    const uint8_t command = SMoCommand::gSize >= 2 ? XPRG_Body[0] : 0;
    switch (command) {
    case SMO_XPRG_CMD_GET_CAPABILITIES:
        if (SMoCommand::gSize == 2 && sState != XprogState::Active) {
            XPRG_Body[1] = XPRG_ERR_OK;
            XPRG_Body[2] = 'S';
            XPRG_Body[3] = 'M';
            XPRG_Body[4] = SMO_XPRG_CONTRACT_VERSION;
            XPRG_Body[5] = SMO_XPRG_CAP_PDI;
            if (SMoTPI::Available()) XPRG_Body[5] |= SMO_XPRG_CAP_TPI_LV | SMO_XPRG_CAP_TPI_HV;
            if (SMoUPDI::Available()) XPRG_Body[5] |= SMO_XPRG_CAP_UPDI_LV;
            if (SMoUPDIHV::Available()) XPRG_Body[5] |= SMO_XPRG_CAP_UPDI_HV;
            SMoCommand::SendResponse(command, 7);
            return;
        }
        break;

    case XPRG_CMD_SET_PARAM: {
        const uint8_t status = SetParam();
        if (sState == XprogState::Active && sMode == XPRG_MODE_UPDI) {
            FinishUPDI(command, status);
            return;
        }
        if (status != XPRG_ERR_OK) DiscardConfiguration();
        Respond(command, status);
        return;
    }

    case XPRG_CMD_ENTER_PROGMODE:
        if (sState == XprogState::Active) break;
        if (SMoCommand::gSize != 2 || sState != XprogState::Selected ||
            (sMode != XPRG_MODE_PDI && sResetMode == kUnselected)) {
            DiscardConfiguration();
            Respond(command, XPRG_ERR_ILLEGAL_PARAM);
            return;
        }
        if (sMode == XPRG_MODE_PDI) SMoPDI::EnterProgmode();
        else if (sMode == XPRG_MODE_TPI) SMoTPI::EnterProgmode(sResetMode);
        else if (sMode == XPRG_MODE_UPDI) {
            const bool eraseToEnter = sEraseToEnter;
            const bool highVoltage = sResetMode == SMO_XPRG_RESET_HV;
            const uint8_t hvSignature[] = {
                sExpectedHVSignature[0], sExpectedHVSignature[1], sExpectedHVSignature[2]
            };
            sEraseToEnter = false;
            sExpectedHVSignature[0] = 0;
            if (highVoltage && !SMoUPDIHV::Available()) XPRG_Body[1] = XPRG_ERR_FAILED;
            else if (highVoltage && !hvSignature[0]) XPRG_Body[1] = XPRG_ERR_ILLEGAL_PARAM;
            else XPRG_Body[1] = SMoUPDI::Enter(eraseToEnter, highVoltage ? hvSignature : nullptr);
        }
        else {
            DiscardConfiguration();
            Respond(command, XPRG_ERR_FAILED);
            return;
        }
        if (XPRG_Body[1] == XPRG_ERR_OK) {
            sState = XprogState::Active;
            if (sMode == XPRG_MODE_UPDI) sConfiguredAt = millis();
            SMoCommand::gProgrammingMode = CMD_XPROG;
            SMoGeneral::gVoltage = sMode == XPRG_MODE_PDI ? 33 : 50; // reported only
        } else {
            // EnterProgmode already disabled the partially initialized IO.
            ResetSession();
        }
        SMoCommand::SendResponse(command, 3);
        return;

    case XPRG_CMD_LEAVE_PROGMODE:
        if (SMoCommand::gSize != 2) break;
        if (sState != XprogState::Active) XPRG_Body[1] = XPRG_ERR_OK;
        else if (sMode == XPRG_MODE_TPI) SMoTPI::LeaveProgmode();
        else if (sMode == XPRG_MODE_UPDI) XPRG_Body[1] = SMoUPDI::Leave();
        else SMoPDI::LeaveProgmode();
        ResetSession();
        SMoCommand::SendResponse(command, 3);
        return;

    default:
        if (sState == XprogState::Active && sMode == XPRG_MODE_UPDI) {
            UPDIRequest(command);
            return;
        }
        if (sState == XprogState::Active && sMode == XPRG_MODE_TPI) {
            if (!ValidTPIRequest(command)) break;
            uint16_t length = 2;
            switch (command) {
            case XPRG_CMD_ERASE: length = SMoTPI::Erase(); break;
            case XPRG_CMD_WRITE_MEM: length = SMoTPI::WriteMem(); break;
            case XPRG_CMD_READ_MEM: length = SMoTPI::ReadMem(); break;
            }
            if (XPRG_Body[1] != XPRG_ERR_OK) {
                SMoTPI::Release();
                ResetSession();
                length = 2;
            }
            SMoCommand::SendResponse(command, length+1);
            return;
        }
        if (sState != XprogState::Active || !XPRGParam.NVMBase ||
            !ValidPDIRequest(command) || (command == XPRG_CMD_ERASE && SMoPDI::PagePending()))
            break;
        uint16_t length = 2;
        switch (command) {
        case XPRG_CMD_ERASE: length = SMoPDI::Erase(); break;
        case XPRG_CMD_WRITE_MEM: length = SMoPDI::WriteMem(); break;
        case XPRG_CMD_READ_MEM: length = SMoPDI::ReadMem(); break;
        case XPRG_CMD_CRC: length = SMoPDI::CRC(); break;
        }
        if (XPRG_Body[1] != XPRG_ERR_OK) {
            SMoPDI::Release();
            ResetSession();
            length = 2;
        }
        SMoCommand::SendResponse(command, length+1);
        return;
    }
    DiscardConfiguration();
    Respond(command, XPRG_ERR_FAILED);
}

void SMoXPROG::XPROG_SetMode()
{
    if (sState == XprogState::Active) {
        SMoCommand::SendResponse(STATUS_CMD_FAILED);
        return;
    }
    DiscardConfiguration();
    if (SMoCommand::gSize != 2) {
        SMoCommand::SendResponse(STATUS_CMD_FAILED);
        return;
    }
    const uint8_t mode = XPRG_Body[0];
    if (mode != XPRG_MODE_PDI && mode != XPRG_MODE_TPI && mode != XPRG_MODE_UPDI) {
        SMoCommand::SendResponse(STATUS_CMD_FAILED);
        return;
    }
    sMode = mode;
    sState = XprogState::Selected;
    sConfiguredAt = millis();
    SMoCommand::SendResponse();
}

bool SMoXPROG::HighVoltageActive()
{
    return sState == XprogState::Active && sMode == XPRG_MODE_TPI && SMoTPI::HighVoltageActive();
}

void SMoXPROG::ResetSession()
{
    sState = XprogState::Idle;
    sMode = sResetMode = kUnselected;
    sEraseToEnter = false;
    sExpectedHVSignature[0] = 0;
    XPRGParam = kDefaultParams;
    if (SMoCommand::gProgrammingMode == CMD_XPROG)
        SMoCommand::gProgrammingMode = 0;
    SMoGeneral::gVoltage = 50;
}

void SMoXPROG::DiscardConfiguration()
{
    if (sState == XprogState::Selected) ResetSession();
}

void SMoXPROG::OnSignOn()
{
    if (sState == XprogState::Active) {
        // Reconnecting after transport loss must not reuse programming state.
        if (sMode == XPRG_MODE_TPI) SMoTPI::Release();
        else if (sMode == XPRG_MODE_UPDI) SMoUPDI::Release();
        else SMoPDI::Release();
        ResetSession();
    } else {
        DiscardConfiguration();
    }
}

void SMoXPROG::PollConfiguration()
{
    const bool activeUPDI = sState == XprogState::Active && sMode == XPRG_MODE_UPDI;
    if ((sState == XprogState::Selected || activeUPDI) &&
        uint32_t(millis() - sConfiguredAt) >= SMoSession::kIdleTimeout) {
        if (activeUPDI) SMoUPDI::Release();
        ResetSession();
        SMoCommand::ResetParser();
    }
}
