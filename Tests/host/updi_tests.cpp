#include "Arduino.h"
#include "SPI.h"
#include "SMoXPROG.h"
#include "SMoUPDI.h"
#include "SMoUPDIHV.h"
#include "SMoSession.h"
#include "updi_device.h"
#include <algorithm>
#include <iostream>

void check(bool, const char *);
std::vector<uint8_t> dispatch(std::vector<uint8_t>);

static void Select()
{
    check(dispatch({0x51,3})[1]==0 && dispatch({0x50,7,7,0})[2]==0,"UPDI select LV");
}

static void Clean()
{
    check(!mockPins[11] && mockPins[10]==HIGH && !mockPins[13] && !mockTCCR2 &&
          !(uint8_t(DDRB)&1) && !SPI.active && !SMoCommand::gProgrammingMode,
          "UPDI cleanup leaked VTG, Timer2, GPIO or programming mode");
}

static std::vector<uint8_t> Read(uint32_t address, uint16_t count)
{
    return dispatch({0x50,5,0,uint8_t(address>>24),uint8_t(address>>16),uint8_t(address>>8),
        uint8_t(address),uint8_t(count>>8),uint8_t(count)});
}

static void InterruptTrafficTests()
{
    unsigned worstWait = 0;
    for (unsigned phase = 0; phase < 80; ++phase) {
        UPDIDevice target("updi-mega0");
        target.Attach();
        target.skewPercent = int(phase%3)-1;
        target.responseIdleBits = 2 + phase%4;
        target.interByteIdleBits = phase & 1 ? 2 : 0;
        target.StartInterruptTraffic(phase);
        for (unsigned i=0; i<256; ++i) target.memory[0x4000+i]=uint8_t(i);
        Select();
        check(dispatch({0x50,1})[2]==0,"UPDI ENTER under Timer0 and 115200 baud RX traffic");
        const auto read=Read(0x4000,256);
        check(read.size()==259 && read[2]==0,"UPDI read with pending interrupts");
        for (unsigned i=0; i<256; ++i)
            check(read[3+i]==i,"UPDI corrupted a byte with pending interrupts");
        check(dispatch({0x50,2})[2]==0 && !target.timing,"UPDI LEAVE interrupt restore");
        check(target.pcReceived>500 && target.timerOverflows>20,"UPDI traffic test missed interrupts");
        worstWait=std::max(worstWait, target.maxIrqWait);
        Clean();
    }
    check(worstWait<=72,"UPDI IRQ service exceeded 72 Timer2 ticks");
    std::cout<<"PASS UPDI IRQ traffic: 80 start phases, both response gaps, target clock skew; worst wait "
             <<worstWait<<" Timer2 ticks\n";
}

void updi_tests()
{
    if (!SMoUPDI::Available()) return;
    const std::vector<uint8_t> enter={0x50,1}, leave={0x50,2}, erase={0x50,3,1,0,0,0,0};
    for (const char *name : {"updi-tiny0","updi-tiny1","updi-mega0"}) {
        UPDIDevice target(name);
        target.Attach();
        Select();
        check(dispatch(enter)[2]==0 && target.breaks==1 && target.frames>20,"UPDI LV initial handshake");
        check(!SMoXPROG::HighVoltageActive() && !mockPins[11] && mockPins[10]==HIGH &&
            mockPins[13] && mockTCCR2==_BV(CS21) && !SPI.active,"UPDI GPIO/Timer2 ownership");
        const auto info=dispatch({0x50,5,8,0,0,0,0,0,32});
        check(info.size()==35 && info[2]==0 && info[13]=='0' && info[19]==0,"UPDI NVM0 SIB padded to 32 bytes");
        for (uint8_t next : {0,2,3})
            check(dispatch({0x51,next})[1]==STATUS_CMD_FAILED,"UPDI changed mode while active");
        check(dispatch(enter)[2]==XPRG_ERR_FAILED,"UPDI repeated ENTER");
        check(dispatch({0x50,7,6,0x10,0})[2]==0,"UPDI NVM base");
        const uint8_t pageSize = std::string(name)=="updi-mega0" ? 128 : 64;
        check(dispatch({0x50,7,5,0,pageSize})[2]==0 &&
            dispatch({0x50,7,2,0,uint8_t(pageSize/2)})[2]==0,"UPDI page geometry");
        const uint8_t flash = pageSize == 128 ? 0x40 : 0x80;
        check(dispatch(erase)[2]==0 && target.erases==1,"UPDI explicit erase");
        check(dispatch({0x50,4,1,2,0,0,flash,0,0,3,0x55,0xaa,0xc3})[2]==0,"UPDI Flash write");
        check(Read(uint16_t(flash)<<8,3)==std::vector<uint8_t>({0x50,5,0,0x55,0xaa,0xc3}),"UPDI Flash readback");
        target.memory[0x1401]=0x20;
        check(dispatch({0x50,4,3,0,0,0,0x14,0,0,1,0x5a})[2]==0 &&
            target.memory[0x1400]==0x5a && target.memory[0x1401]==0x20,"UPDI EEPROM byte update");
        check(dispatch({0x50,4,4,0,0,0,0x12,0x81,0,1,0xa5})[2]==0 &&
            target.memory[0x1281]==0xa5,"UPDI fuse update");
        check(dispatch({0x50,4,5,0,0,0,0x12,0x8a,0,1,0x3a})[2]==0 &&
            target.memory[0x128a]==0x3a,"UPDI lock update");
        target.memory[0x1300]=0x55;
        target.memory[0x1301]=0x00;
        check(dispatch({0x50,4,6,0,0,0,0x13,1,0,1,0xa5})[2]==0 &&
            target.memory[0x1300]==0x55 && target.memory[0x1301]==0xa5,"UPDI User Row byte update");
        check(Read(0xffff,1)[2]==0 && Read(0xff00,256).size()==259,"UPDI full 16-bit read span");
        const auto before=target.frames;
        check(Read(0xffff,2)[2]==XPRG_ERR_ILLEGAL_PARAM && target.frames==before,
            "UPDI out-of-bounds read issued wire transactions");
        Clean();
        Select();
        check(dispatch(enter)[2]==0 && dispatch(leave)[2]==0,"UPDI recovery and LEAVE");
        Clean();
    }

    UPDIDevice target("updi-tiny1-locked");
    target.Attach();
    for (int adc : {0, 820}) {
        mockADC=adc;
        Select();
        check(dispatch(enter)[2]==XPRG_ERR_TIMEOUT && !target.frames,"UPDI started signalling after ADC fault");
        Clean();
    }
    mockADC=-1;
    Select();
    check(dispatch(enter)[2]==XPRG_ERR_LOCKED && !target.erases,"UPDI LOCKED erased without permission");
    Clean();
    Select();
    check(dispatch({0x50,7,8,1})[2]==0,"UPDI one-shot erase authorization");
    check(dispatch({CMD_SIGN_ON})[1]==0 && dispatch(enter)[2]==XPRG_ERR_ILLEGAL_PARAM && !target.erases,
        "UPDI reconnect retained permission to erase");
    Select();
    check(dispatch(enter)[2]==XPRG_ERR_LOCKED,"UPDI new selection reused permission to erase");
    Select();
    check(dispatch({0x50,7,8,1})[2]==0 && dispatch(enter)[2]==0 &&
        target.erases==1 && !target.locked,"UPDI explicit erase-to-enter");
    check(dispatch(leave)[2]==0,"UPDI leave after unlock");
    Clean();
    for (unsigned fault=0; fault<7; ++fault) {
        target.badParity=fault==0;
        target.badStop=fault==1;
        target.absent=fault==2;
        target.nvmVersion=fault==3 ? '2' : '0';
        target.collide=fault==4;
        target.extraIrqTicks=fault==5 ? 40 : 0;
        target.stalledClock=fault==6;
        const uint8_t errors[]={XPRG_ERR_FAILED,XPRG_ERR_FAILED,XPRG_ERR_TIMEOUT,
            XPRG_ERR_ILLEGAL_PARAM,XPRG_ERR_COLLISION,XPRG_ERR_TIMEOUT,XPRG_ERR_TIMEOUT};
        Select();
        check(dispatch(enter)[2]==errors[fault],"UPDI failed entry status");
        check(!target.timing,"UPDI fault kept interrupts masked");
        Clean();
    }
    target.stalledClock=false;
    Select();
    check(dispatch(enter)[2]==0,"UPDI failed to recover after injected faults");
    check(dispatch({0x50,7,6,0x10,0})[2]==0,"UPDI NVM config in recovered session");
    target.loseCommitAck=true;
    check(dispatch(erase)[2]==XPRG_ERR_TIMEOUT && target.erases==2,"UPDI target ACK loss replayed erase");
    Clean();
    target.loseCommitAck=false;
    Select();
    check(dispatch(enter)[2]==0,"UPDI failed to recover after lost target ACK");
    check(dispatch({0x50,7,6,0x10,0})[2]==0,"UPDI NVM config before busy timeout");
    target.busy=true;
    check(dispatch(erase)[2]==XPRG_ERR_TIMEOUT && target.erases==2,"UPDI NVM timeout issued an erase");
    Clean();
    target.busy=false;
    Select();
    check(dispatch(enter)[2]==0,"UPDI failed to recover after NVM timeout");
    mockTime+=SMoSession::kIdleTimeout;
    SMoSession::Poll();
    Clean();
    std::cout<<"PASS UPDI LV 8E2/guard and 16-bit NVM0 for tiny0/tiny1/mega0, faults, cleanup, one-shot erase\n";
    InterruptTrafficTests();
}

static void SelectHV()
{
    check(dispatch({0x51,3})[1]==0 && dispatch({0x50,7,7,1})[2]==0,"UPDI HV explicit selection");
}

void updi_hv_tests()
{
    if (!SMoUPDIHV::Available()) return;
    const std::vector<uint8_t> enter={0x50,1}, auth={0x50,7,0x81,0x1e,0x94,0x21};
    {
        UPDIDevice target("updi-hv-tiny1");
        target.Attach();
        SelectHV();
        check(dispatch(enter)[2]==XPRG_ERR_ILLEGAL_PARAM && !target.hvPulses && !target.hvPowered,
              "UPDI HV entered without target");
        SelectHV();
        check(dispatch({0x50,7,0x81,0x00,0x94,0x21})[2]==XPRG_ERR_ILLEGAL_PARAM,
              "UPDI HV accepted invalid AVR signature");
        SelectHV();
        check(dispatch(auth)[2]==0, "UPDI HV target consent");
        check(dispatch({0x50,7,8,1})[2]==XPRG_ERR_ILLEGAL_PARAM &&
              dispatch(enter)[2]==XPRG_ERR_ILLEGAL_PARAM && !target.hvPulses,
              "UPDI HV combined activation with erase-to-enter");
        SelectHV();
        check(dispatch(auth)[2]==0 && dispatch({CMD_SIGN_ON})[1]==0 &&
              dispatch(enter)[2]==XPRG_ERR_ILLEGAL_PARAM && !target.hvPulses,
              "UPDI HV authorization survived SIGN_ON");
        SelectHV();
        check(dispatch(auth)[2]==0, "UPDI HV stage before expiry");
        mockTime+=SMoSession::kIdleTimeout;
        SMoSession::Poll();
        check(dispatch(enter)[2]==XPRG_ERR_ILLEGAL_PARAM && !target.hvPulses,
              "UPDI HV authorization survived expiry");

        SelectHV();
        check(dispatch(auth)[2]==0 && !target.hvPowered && !target.hvPulses,
              "UPDI HV SET_PARAM switched the adapter");
        check(dispatch(enter)[2]==0 && target.hvPulses==1, "UPDI HV ENTER");
        check(!target.hvPulseHigh && !target.hvRouted && !target.hvPumpOn &&
              target.hvPowered && target.hvHandshakes==1 &&
              target.hvPulseEdges==1 && target.hvEnd-target.hvStart==500 &&
              target.hvSwitchedAt-target.hvEnd>=250 &&
              target.hvWakeAt-target.hvSwitchedAt>=5001,
              "UPDI HV order or pulse width");
        check(!mockPins[11] && mockPins[10]==HIGH && !SMoXPROG::HighVoltageActive(),
              "UPDI HV after entry kept HV or armed the HV idle timer");
        check(Read(0x1100,3)==std::vector<uint8_t>({0x50,5,0,0x1e,0x94,0x21}),"UPDI HV signature");
        check(dispatch({0x51,3})[1]==STATUS_CMD_FAILED && dispatch(enter)[2]==XPRG_ERR_FAILED &&
              target.hvPulses==1,"UPDI HV active mode changed or replayed");
        check(dispatch({0x50,2})[2]==0,"UPDI HV LEAVE");
        check(!target.hvPowered && !target.hvPulseHigh && mockPinModes[17]==INPUT,
              "UPDI HV LEAVE adapter cleanup");
        Clean();
        Select();
        check(dispatch(enter)[2]!=XPRG_ERR_OK && target.hvPulses==1,"UPDI LV fell back to HV");
        Clean();
    }

    {
        UPDIDevice target("updi-hv-tiny0");
        target.Attach();
        SelectHV();
        check(dispatch({0x50,7,0x81,0x1e,0x91,0x23})[2]==0 && dispatch(enter)[2]==0 &&
              target.hvPulses==1, "UPDI HV matched a second shared-pin target");
        check(dispatch({0x50,2})[2]==0,"UPDI HV LEAVE for tinyAVR 0");
        Clean();
    }

    for (unsigned fault=0; fault<10; ++fault) {
        UPDIDevice target("updi-hv-tiny1");
        target.Attach();
        target.hvPresent=fault!=0;
        target.hvExternalPower=fault==1;
        target.hvBadPOR=fault==2;
        target.hvRailReady=fault!=3;
        target.absent=fault==4;
        target.hvUnsafeLine=fault==5;
        target.hvWakeStuck=fault==6;
        target.locked=fault==7;
        if (fault==8) target.memory[0x1102]^=1;
        if (fault==9) target.hvVtgRiseUs=5900;
        const uint8_t errors[]={XPRG_ERR_TIMEOUT,XPRG_ERR_TIMEOUT,XPRG_ERR_TIMEOUT,XPRG_ERR_TIMEOUT,
            XPRG_ERR_TIMEOUT,XPRG_ERR_TIMEOUT,XPRG_ERR_TIMEOUT,XPRG_ERR_LOCKED,
            XPRG_ERR_ILLEGAL_PARAM,XPRG_ERR_TIMEOUT};
        SelectHV();
        check(dispatch(auth)[2]==0 && dispatch(enter)[2]==errors[fault],"UPDI HV failed entry status");
        check(target.hvPulseEdges==unsigned(fault!=1 && fault!=9) &&
              target.hvPulses==unsigned(fault==2 || (fault>=4 && fault<=8)) &&
              !target.erases && !target.writes && !target.hvPowered && !target.hvPulseHigh &&
              !target.hvRouted && !target.hvPumpOn && mockPinModes[17]==INPUT,
              "UPDI HV failed entry cleanup or unwanted pulse");
        check(dispatch(enter)[2]==XPRG_ERR_ILLEGAL_PARAM, "UPDI HV failed ENTER kept authorization");
        Clean();
    }

    for (bool powerLoss : {false,true}) {
        UPDIDevice target("updi-hv-tiny1");
        target.Attach();
        SelectHV();
        check(dispatch(auth)[2]==0 && dispatch(enter)[2]==0,"UPDI HV entry before link loss");
        if (powerLoss) {
            target.HVPower(false);
            check(Read(0x1100,3)[2]!=XPRG_ERR_OK,"UPDI HV read after target power loss");
        } else {
            mockTime+=SMoSession::kIdleTimeout;
            SMoSession::Poll();
        }
        check(!target.hvPowered && !target.hvPulseHigh && target.hvPulses==1,
              "UPDI HV active fault kept adapter energized");
        Clean();
    }

    {
        UPDIDevice target("updi-hv-tiny1");
        target.Attach();
        target.hvVtgRiseUs=1200;
        SelectHV();
        check(dispatch(auth)[2]==0 && dispatch(enter)[2]==0 &&
              target.hvStart-target.hvPowerAt>=1400,"UPDI HV waited for VTG to stabilize");
        check(dispatch({0x50,2})[2]==0,"UPDI HV LEAVE after delayed VTG");
        Clean();
    }
    {
        UPDIDevice target("updi-hv-tiny1");
        target.HVSelect(true);
        target.HVPump(true);
        target.AdvanceHV(10000);
        target.HVPower(true);
        target.AdvanceHV(200);
        check(!target.hvPulseHigh && !target.hvPulses,
              "UPDI HV select and pump bypassed the PROGRST clamp");
        target.HVClamp(false);
        target.AdvanceHV(5000);
        check(target.hvPulseHigh && target.hvPulses==1,
              "UPDI HV model incorrectly cut off PROGRST with PD2 still low");
        target.HVClamp(true);
        check(!target.hvPulseHigh && target.hvRouted,
              "UPDI HV clamp did not terminate the pulse with the contact still selected");
        target.AdvanceHV(250);
        target.HVPump(false);
        target.HVSelect(false);
        target.HVPower(false);
    }
    std::cout<<"PASS UPDI HV: authorization, VTG, PROGRST clamp and pulse, data return, wake, cleanup and no fallback\n";
}
