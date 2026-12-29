// -*- mode: c++; tab-width: 4; indent-tabs-mode: nil -*-
//
// ScratchMonkey 0.1        - STK500v2 compatible programmer for Arduino
//
// File: SMoTPI.cpp       - Tiny Programming Interface (TPI) 
//

// This part of ScratchMonkey is written by Hisashi Ito <info at mewpro.cc> (c) 2015
// in order to support HVprog2, an STK500 clone open hardware that you can buy or make.
// http://mewpro.cc/2016/01/20/how-to-use-hvprog2/
//
// Derived from source codes of LUFA AVRISP mkII clone, avrdude,
// and ATtiny4_5_9_10_20_40Programmer.ino

// The same license as main part applies.

#include <SPI.h>
#include <util/parity.h>
#include "SMoCommand.h"
#include "SMoGeneral.h"
#include "SMoConfig.h"
#include "SMoSafety.h"
#include "SMoXPROG.h"
#include "SMoTPI.h"
#include "SMoSerialFrame.h"

static uint8_t sReceiveError = XPRG_ERR_OK;

#if defined(SMO_TPI_SIMULATION) && (defined(__AVR__) || !defined(SMO_HOST_MOCK))
#error SMO_TPI_SIMULATION requires the native mock Arduino environment
#endif

static bool sOwnsTarget;
static bool sSPIActive;
static bool sHighVoltageActive;
static bool sHighVoltageUsed;

bool SMoTPI::Available()
{
#if defined(SMO_TPI_SIMULATION) && SMO_LAYOUT==SMO_LAYOUT_HVPROG2
    return true;
#else
    return false;
#endif
}

bool SMoTPI::HighVoltageActive() { return sHighVoltageActive; }

void SMoTPI::MarkHighVoltageUsed()
{
    if (Available()) sHighVoltageUsed = true;
}

//                                 B0x10pi00 x=rw, p=direct, i=postinc
#define TPI_CMD_SLD                B00100000
#define TPI_CMD_SST                B01100000
#define TPI_CMD_SSTPR              B01101000
//                                 Bxaa1aaaa x=rw, aaaaaa=address(+NVMBASE)
#define TPI_CMD_SIN(a)            (B00010000 | (a & B110000) << 1 | (a & B1111))
#define TPI_CMD_SOUT(a)           (B10010000 | (a & B110000) << 1 | (a & B1111))
//                                 B1x00rrrr x=rw, rrrr=Control/Status register                                     
#define TPI_CMD_SLDCS              B10000000
#define TPI_CMD_SSTCS              B11000000
//
#define TPI_CMD_SKEY               B11100000

#define REG_TPISR                  0x00
#define NVMEN    1

#define REG_TPIPCR                 0x02
#define GT0      0
#define GT1      1
#define GT2      2

#define REG_TPIIR                  0x0F

#define POINTER_UNCHANGED          0
#define POINTER_POST_INC           B00000100

//
// NVM Programming commands
#define NO_OPERATION           0x00
#define CHIP_ERASE             0x10
#define SECTION_ERASE          0x14
#define WORD_WRITE             0x1D // ATtiny4/5/9/10
#define DWORD_WRITE            WORD_WRITE // ATtiny20
#define CODE_WRITE             WORD_WRITE // ATtiny40
// Non-Volatile Memory Busy
#define NVMBSY 7

static uint8_t sPageMask = 1;

/*
* send two byte in two TPI frame (24 bits)
* (1 start + 8 data + 1 parity + 2 stop) * 2
* using 3 SPI data bytes (3 x 8 = 24 clocks)
*/
static void
TPIStore(uint8_t c, uint8_t d)
{
    union {
      uint32_t l;
      uint8_t c[4];
    } data;

    data.l = 0UL;
    data.c[1] = d;
    data.l <<= 4;
    data.c[0] = c;
    data.l <<= 1;
    data.c[1] |= parity_even_bit(c) << 1 | 0x0C;
    data.c[2] |= parity_even_bit(d) << 5 | 0xC0;
    SPI.transfer((uint8_t*)&data.c[0], 3);
}

/*
* send one byte in one TPI frame (12 bits)
* 4 idle + 1 start + 8 data + 1 parity + 2 stop
* using 2 SPI data bytes (2 x 8 = 16 clocks)
*/
static void
TPITransfer(uint8_t c)
{
    union {
      uint16_t i;
      uint8_t c[2];
    } data;
    
    data.i = 0U;
    data.c[0] = c;
    data.i <<= 5;
    data.i |= parity_even_bit(c) << 13 | 0xC00F;
    SPI.transfer((uint8_t*)&data.c[0], 2);
}

/*
* receive TPI 12-bit format byte data
* via SPI 3 bytes (24 clocks)
*/
static bool
TPILoad(uint8_t c, uint8_t *p)
{
    TPITransfer(c);
    SMoSerialFrameReader reader;
    pinMode(MOSI, INPUT);
    sReceiveError = reader.Read(p);
    pinMode(MOSI, OUTPUT);
    return sReceiveError == XPRG_ERR_OK;
}

static void
TPISendKey(void)
{
    TPITransfer(TPI_CMD_SKEY);
    TPIStore(0xFF, 0x88); // keys
    TPIStore(0xD8, 0xCD);
    TPIStore(0x45, 0xAB);
    TPIStore(0x89, 0x12);
}

static void
TPISendIdle(void)
{
    // send equal to or more than 12 idle bits
    SPI.transfer(0xFF);
    SPI.transfer(0xFF);
}

static bool TPIEnableTarget(bool highVoltage)
{
#if SMO_LAYOUT==SMO_LAYOUT_HVPROG2
    sOwnsTarget = true;
    digitalWrite(SMO_HVENABLE, LOW);
    pinMode(SMO_HVENABLE, OUTPUT);
    digitalWrite(SMO_HVRESET, HIGH); // T1 on: PROGRST clamped
    pinMode(SMO_HVRESET, OUTPUT);

    analogWrite(SMO_SVCC, 0);
    if (!SMoWaitVoltage(false)) return false;
    // TC7SZ125F is a logic buffer. Use a constant high input for VTG.
    analogWrite(SMO_SVCC, 255);
    if (!SMoWaitVoltage(true)) return false;

    if (highVoltage) {
        SMoTPI::MarkHighVoltageUsed();
        digitalWrite(SMO_HVENABLE, HIGH);
        // Model allowance only. Measure MAX662A settling on the real board.
        delay(10);
        digitalWrite(SMO_HVRESET, LOW); // release clamp onto the 12 V branch
        sHighVoltageActive = true;
    } else {
        digitalWrite(SMO_HVRESET, LOW); // shutdown branch rises toward VCC
        delay(128); // ATtiny4/5/9/10 tTOUT; analog RESET threshold still needs measurement
        digitalWrite(SMO_HVRESET, HIGH); // hold RESET low throughout LV communication
    }
    delayMicroseconds(2); // model guard; qualify at the actual RESET pin

    // PB4 is SPI SS only. Preload idle-high data/clock before making outputs.
    digitalWrite(SS, HIGH);
    pinMode(SS, OUTPUT);
    digitalWrite(MOSI, HIGH);
    digitalWrite(SCK, HIGH);
    pinMode(MISO, INPUT);
    digitalWrite(MISO, LOW);
    SPI.begin();
    SPI.beginTransaction(SPISettings(2000000, LSBFIRST, SPI_MODE3));
    sSPIActive = true;
    TPISendIdle(); // 16 clocks with TPIDATA high
    return true;
#else
    (void)highVoltage;
    return false;
#endif
}

static void TPIDisableTarget()
{
#if SMO_LAYOUT==SMO_LAYOUT_HVPROG2
    if (!sOwnsTarget) return;
    digitalWrite(SMO_HVENABLE, LOW);
    digitalWrite(SMO_HVRESET, HIGH); // do not release residual charge on C8
    sHighVoltageActive = false;
    if (sSPIActive) {
        SPI.endTransaction();
        SPI.end();
        sSPIActive = false;
    }
    const uint8_t pins[] = {MOSI, MISO, SCK, SS};
    for (uint8_t pin : pins) {
        pinMode(pin, INPUT);
        digitalWrite(pin, LOW); // no pull-up into an unpowered target
    }
    analogWrite(SMO_SVCC, 0);
    sOwnsTarget = false;
#endif
}

static uint16_t
TPITimeout()
{
    TPIDisableTarget();
    XPRG_Body[1] = sReceiveError == XPRG_ERR_FAILED ? XPRG_ERR_FAILED : XPRG_ERR_TIMEOUT;
    return 2;
}

static bool
WaitWhileNVMControllerBusy(void)
{
    uint8_t s;
    uint32_t time = millis();
    do {
        if (!TPILoad(TPI_CMD_SIN(SMoXPROG::XPRGParam.NVMCSR), &s))
            return false;
        if (millis() - time > DEFAULTTIMEOUT)
            return false;
    } while (s & _BV(NVMBSY));
    return true;
}

//----------------------------------------------------------------------------------------

uint16_t
SMoTPI::EnterProgmode(uint8_t resetMode)
{
    // An AVR build advertises no TPI capability pending hardware qualification.
    // Once HV was used, GPIO alone cannot prove C8 is safe to release in LV.
    if (!Available() || resetMode > SMO_XPRG_RESET_HV ||
        (resetMode == SMO_XPRG_RESET_LV && sHighVoltageUsed)) {
        XPRG_Body[1] = XPRG_ERR_FAILED;
        return 2;
    }
    sReceiveError = XPRG_ERR_OK;
    if (!TPIEnableTarget(resetMode == SMO_XPRG_RESET_HV))
        return TPITimeout();
    uint8_t identity = 0;
    // Only the non-mutating identity read can be retried transparently.
    // Retrying a post-increment memory read could silently skip a byte.
    for (uint8_t attempt = 0; attempt < 3; ++attempt)
        if (TPILoad(TPI_CMD_SLDCS | REG_TPIIR, &identity))
            break;
    if (sReceiveError != XPRG_ERR_OK)
        return TPITimeout();
    if (identity != 0x80) {
        sReceiveError = XPRG_ERR_FAILED;
        return TPITimeout();
    }

    /* Direction change guard time to 0 CLK bits */
    TPIStore(TPI_CMD_SSTCS | REG_TPIPCR, _BV(GT2) | _BV(GT1) | _BV(GT0));

    /* Enable access to the XPROG NVM bus by sending the documented NVM access key to the device */
    TPISendKey();

    /* Wait until the NVM bus becomes active */
    uint8_t s;
    uint32_t started = millis();
    do {
        /* Send the SLDCS command to read the TPI STATUS register to see the NVM bus is active */
        if ((uint32_t)(millis() - started) >= DEFAULTTIMEOUT ||
            !TPILoad(TPI_CMD_SLDCS | REG_TPISR, &s))
            return TPITimeout();
    } while (!(s & _BV(NVMEN)));

 //-----------------------------------------------------------------------------------------------   
    /* determine write size */
    TPIStore(TPI_CMD_SOUT(SMoXPROG::XPRGParam.NVMCMD), NO_OPERATION);
    TPIStore(TPI_CMD_SSTPR | 0, 0xC1); // location of the second byte of signature
    TPIStore(TPI_CMD_SSTPR | 1, 0x3F);

    uint8_t c;
    if (!TPILoad(TPI_CMD_SLD | POINTER_UNCHANGED, &c))
        return TPITimeout();
    if (c == 0x8F) // 512B Flash memory
        sPageMask = 1; // 2 bytes at a time
    else if (c >= 0x90 && c <= 0x92) // tiny10/20/40: 2/4/8 bytes per write
        sPageMask = _BV((c & 0x0F) + 1) - 1;
    else {
        sReceiveError = XPRG_ERR_FAILED;
        return TPITimeout();
    }
//-----------------------------------------------------------------------------------------------    
    XPRG_Body[1] = XPRG_ERR_OK;
    return 2;
}

uint16_t
SMoTPI::LeaveProgmode()
{
    TPIStore(TPI_CMD_SSTCS | REG_TPISR, 0x00);
    TPIDisableTarget();
    XPRG_Body[1] = XPRG_ERR_OK;
    return 2;
}

uint16_t
SMoTPI::Erase()
{
    uint8_t mode     = XPRG_Body[1];
    //SMoGeneral::gAddress.c[3] = XPRG_Body[2];
    //SMoGeneral::gAddress.c[2] = XPRG_Body[3];
    //SMoGeneral::gAddress.c[1] = XPRG_Body[4];
    //SMoGeneral::gAddress.c[0] = XPRG_Body[5];
  
    TPIStore(TPI_CMD_SOUT(SMoXPROG::XPRGParam.NVMCMD), mode == XPRG_ERASE_CHIP ? CHIP_ERASE : SECTION_ERASE);

    TPIStore(TPI_CMD_SSTPR | 0, XPRG_Body[5] | 1);
    TPIStore(TPI_CMD_SSTPR | 1, XPRG_Body[4]);
    TPIStore(TPI_CMD_SST | POINTER_UNCHANGED, 0x55); // dummy write

    if (!WaitWhileNVMControllerBusy())
        return TPITimeout();
    XPRG_Body[1] = XPRG_ERR_OK;
    return 2;
}

uint16_t
SMoTPI::WriteMem()
{
    uint8_t memcode = XPRG_Body[1];
    //uint8_t mode = XPRG_Body[2];
    //SMoGeneral::gAddress.c[3] = XPRG_Body[3];
    //SMoGeneral::gAddress.c[2] = XPRG_Body[4];
    //SMoGeneral::gAddress.c[1] = XPRG_Body[5];
    //SMoGeneral::gAddress.c[0] = XPRG_Body[6];
    uint16_t numBytes = XPRG_Body[7] << 8 | XPRG_Body[8];
    uint8_t *data = &XPRG_Body[9];

    const uint8_t writeMask = (memcode == XPRG_MEM_TYPE_FUSE || memcode == XPRG_MEM_TYPE_LOCKBITS) ? 1 : sPageMask;
    const uint16_t startAddress = uint16_t(XPRG_Body[5]) << 8 | XPRG_Body[6];

    TPIStore(TPI_CMD_SOUT(SMoXPROG::XPRGParam.NVMCMD), WORD_WRITE);
    if (numBytes & 1)
        data[numBytes++] = 0xFF; // padding

    /* Send the address of the location to write to */
    TPIStore(TPI_CMD_SSTPR | 0, XPRG_Body[6]);
    TPIStore(TPI_CMD_SSTPR | 1, XPRG_Body[5]);

    uint16_t i = 0;
    do {
        do {
            TPIStore(TPI_CMD_SST | POINTER_POST_INC, *data++);
            i++;
            TPIStore(TPI_CMD_SST | POINTER_POST_INC, *data++);
            i++;
            if (i == numBytes) {
                while ((startAddress + i) & writeMask) { // write dummy bytes
                    TPISendIdle();
                    TPIStore(TPI_CMD_SST | POINTER_POST_INC, 0xFF);
                    i++;
                    TPIStore(TPI_CMD_SST | POINTER_POST_INC, 0xFF);
                    i++;
                }
                break;
            }
            if (((startAddress + i) & writeMask) == 0)
                break;
            TPISendIdle();
        } while (1);
        if (!WaitWhileNVMControllerBusy())
            return TPITimeout();
    } while (i < numBytes);

    XPRG_Body[1] = XPRG_ERR_OK;
    return 2;
}

uint16_t
SMoTPI::ReadMem()
{
    //uint8_t memcode = XPRG_Body[1];
    //SMoGeneral::gAddress.c[3] = XPRG_Body[2];
    //SMoGeneral::gAddress.c[2] = XPRG_Body[3];
    //SMoGeneral::gAddress.c[1] = XPRG_Body[4];
    //SMoGeneral::gAddress.c[0] = XPRG_Body[5];
    uint16_t numBytes = XPRG_Body[6] << 8 | XPRG_Body[7];
    uint8_t *outData = &XPRG_Body[2];
    
    /* Set the NVM control register to the NO OP command for memory reading */
    TPIStore(TPI_CMD_SOUT(SMoXPROG::XPRGParam.NVMCMD), NO_OPERATION);

    /* Send the address of the location to read from */
    TPIStore(TPI_CMD_SSTPR | 0, XPRG_Body[5]);
    TPIStore(TPI_CMD_SSTPR | 1, XPRG_Body[4]);

    for (uint16_t i = 0; i < numBytes; i++) {
        if (!TPILoad(TPI_CMD_SLD | POINTER_POST_INC, outData++))
            return TPITimeout();
    }
    XPRG_Body[1] = XPRG_ERR_OK;
    return numBytes + 2;
}

uint16_t
SMoTPI::CRC()
{
    XPRG_Body[1] = XPRG_ERR_FAILED;
    return 2;
}

void SMoTPI::Release() { TPIDisableTarget(); }
