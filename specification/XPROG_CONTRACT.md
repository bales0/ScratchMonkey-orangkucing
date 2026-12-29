# ScratchMonkey XPROG – kontrakt 2 (A6)

Firmware pro HVprog2 a integrovaný AVRDUDE musí používat stejnou verzi
kontraktu. Identifikace programátoru zůstává STK500_2. Profily ISP, HVSP
a HVPP zůstávají standardní a neposílají tento dotaz.

| Profil AVRDUDE | Režim | Dostupnost v A6 |
|---|---|---|
| `scratchmonkey_pdi` | PDI, bez 12 V | Firmware hlásí schopnost 0x01 a povolí ENTER. |
| `scratchmonkey_tpi` | TPI LV | Dostupný jen v nativním modelu s potvrzeným bitem 1. |
| `scratchmonkey_hvtpi` | TPI HV | Dostupný jen v nativním modelu s potvrzeným bitem 2. |
| `scratchmonkey_updi` | UPDI LV | Dostupný v nativním modelu s potvrzeným bitem 3 a NVMCTRL v0. |
| `scratchmonkey_hvupdi` | UPDI HV | Nativní model adaptéru s bitem 4, pouze definice `t1616`. |

## Rámec a odpovědi

Každý zápis v tabulkách je hexadecimální. Rámec je
`1B seq len_hi len_lo 0E body xor`. XOR všech bajtů včetně kontrolního
bajtu je nula. Tělo je nejvýše 275 B. Adresy READ/WRITE jsou 32bitové a
přenášejí se big-endian. Délka dat READ/WRITE je 1 až 256 B.

| Operace | Tělo požadavku | Tělo odpovědi |
|---|---|---|
| Schopnosti | `50 80` | `50 80 00 53 4D 02 mask`, přesně 7 B |
| Volba protokolu | `51 mode` | `51 status`, přesně 2 B |
| Nastavení parametru | `50 07 param data…` | `50 07 status`, přesně 3 B |
| ENTER | `50 01` | `50 01 status` |
| LEAVE | `50 02` | `50 02 status` |
| READ | `50 05 type addr[4] len[2]` | `50 05 status data[len]` při úspěchu, 3 B při chybě |
| WRITE | `50 04 type flags addr[4] len[2] data[len]` | `50 04 status` |

Maska schopností používá bit 0 PDI, bit 1 TPI LV, bit 2 TPI HV, bit 3
UPDI LV a bit 4 UPDI HV. Build pro ATmega32 hlásí pouze bit 0.
Nativní model TPI hlásí masku 07, samostatný model UPDI LV masku 09
a model UPDI LV/HV masku 19. AVRDUDE vyžaduje
správný opcode, subcommand, délku, status, značku SM a verzi 2. Stará verze,
chybějící schopnost či neznámý typ programátoru končí před SETMODE a ENTER.
Příkaz SETMODE používá 00 PDI, 02 TPI, 03 UPDI. 01 JTAG zůstává vyhrazený
pro jiné programátory.

Stavy XPROG jsou 00 OK, 01 FAILED, 02 COLLISION, 03 TIMEOUT,
04 ILLEGAL_PARAM, 05 LOCKED, 06 CRC. Build pro ATmega32 odmítne i platný požadavek o ENTER TPI nebo UPDI
stavem 01. Neúplná volba vrátí 04. Odmítnutý
SETMODE vrací standardní STK500v2 status CMD_FAILED (C0).

## Parametry

| ID | Význam | Data | Kdy |
|---|---|---|---|
| 01 | NVMBASE PDI | 4 B adresa, big-endian | po ENTER, před přístupem k NVM |
| 02 | EEPPAGESIZE | 2 B počet bajtů, big-endian | po ENTER, před stránkovým zápisem EEPROM |
| 03 / 04 | NVMCMD / NVMCSR TPI | po 1 B, adresy registrů | po ENTER TPI, hodnoty menší než 64 |
| 05 | FLPAGESIZE | 2 B počet bajtů, big-endian | po ENTER, před stránkovým zápisem Flash |
| 06 | NVMCMD_ADDRX UPDI | 2 B adresa, big-endian | po ENTER UPDI, pro NVMCTRL v0 adresa 1000 |
| 07 | 12V_UPDI_ACTIVATION | 00 LV, 01 HV | po SETMODE UPDI a před ENTER |
| 08 | CHIP_ERASE_TO_ENTER | 00 zrušení, 01 jednorázové povolení | 01 pouze v modelu po volbě UPDI LV, před ENTER |
| 80 | ScratchMonkey TPI reset | 00 LV, 01 HV | po SETMODE TPI a před ENTER |
| 81 | ScratchMonkey UPDI HV signatura | 3 B signatury, v A6 `1E 94 21` | po `50 07 07 01`, před ENTER HV |

Privátní subcommand 80 dotazu na schopnosti a parametr 80 v SET_PARAM
jsou v různých polích. Číslo 05 je standardní XPROG parametr z upstreamu.
PDI zachovává typy APPL 01, BOOT 02, EEPROM 03, FUSE 04, LOCKBITS 05,
USERSIG 06 a FACTORY_CALIBRATION 07. UPDI používá DATA 00 pro čtení
adres 0000 až FFFF a SIB 08 pro čtení 32 B od adresy 0. Firmware
doplňuje 16B SIB typu NVMCTRL v0 nulami. Zápisy používají typ podle
paměti a kontrolují hranice stránky. Podporované profily STK600 dál
používají své vlastní nastavení resetu, napětí a propojovací desky.

## Stav a bezpečné ukončení

Po resetu je relace prázdná. SETMODE zakládá novou volbu. Opakovaný
SETMODE před vstupem začíná znovu bez dřívější volby napětí. U aktivní
relace SETMODE ani opakovaný ENTER nic nepřepne. Nová volba je možná až
po LEAVE. Zvolený TPI nebo UPDI přijme vlastní parametr napětí. UPDI LV
může přijmout také parametr 08. Před dalším ENTER je potřeba nová volba
po odmítnutí, LEAVE nebo opětovném
SIGN_ON. Staged konfigurace se po 30 s zahodí a vyčistí se rozpracovaný
rámec. Dotaz na schopnosti lhůtu neobnovuje. Aktivní UPDI má samostatnou
30s lhůtu, kterou obnoví pouze úspěšný příkaz UPDI. Při chybě linky,
SIGN_ON a expiraci se uvolní PB0, zastaví Timer2 a vypne VTG. U UPDI HV
se také vypne MAX662A, PROGRST zůstane stažený a PC1 se uvolní.

Zamčený čip vrátí LOCKED před odesláním programovacího klíče. AVRDUDE
smí poslat povolení 08 = 01 pouze při výslovném `-e` bez `-n`. Firmware
povolení spotřebuje před ENTER a nejdřív zkontroluje SIB a stav LOCKED.
AVRDUDE po ztrátě potvrzení hlásí chybu. Po úspěchu otevře běžnou relaci
a ověří signaturu. Zamčený čip dovoluje ověřit SIB, signaturu až po
úspěšném explicitním odemčení.

V modelu UPDI HV platí volba signatury jen pro právě připravenou relaci.
Spotřebuje se před ENTER. Signatura ve zprávě deklaruje cílový typ.
Model sleduje VTG, vybírá větev přes PC1 a řídí impulz na PROGRST. Skutečná signatura
se následně kontroluje přes UPDI. LV parametr 08 = 01
se s UPDI HV odmítá. AVRDUDE po zamčeném cíli nebo po ztrátě potvrzení
ENTER relaci ukončí bez dalšího impulzu. Následný čipový ERASE u už
aktivního NVMCTRL v0 může pokračovat v téže relaci.

PDI může vstoupit před nastavením NVMBASE. Přístup k NVM je povolen až po
jeho potvrzení. Po LEAVE, chybě s ukončením nebo novém SIGN_ON se adresy a
velikosti stránek vymažou. SIGN_ON ukončí TPI a odpojí rozpracovanou PDI relaci bez
potvrzení dat v bufferu. Po nejednoznačné odpovědi AVRDUDE nehraje mutující
příkaz znovu a u již vybraného režimu se pokusí o LEAVE.

Fragment PDI bez příznaku WRITE ponechá data pouze ve volatilním bufferu
cíle. Navazující fragment musí být souvislý a v témže typu paměti a
stránce. Dokud je stránka rozpracovaná, firmware nepřijme změnu parametrů
ani ERASE. LEAVE ruší volatilní buffer bez zápisu Flash. Po výpadku, kdy
s cílem už nelze komunikovat, se řídicí stav vymaže a první zápis nové
stránky vždy nejdřív explicitně vyčistí příslušný buffer. Při 512B
stránce se mezi dvěma 256B částmi buffer nemaže a do Flash se potvrdí
jen závěrečný fragment. Viz [XMEGA AU Manual, část PDI a NVM](https://ww1.microchip.com/downloads/en/DeviceDoc/Atmel-8331-8-and-16-bit-AVR-Microcontroller-XMEGA-AU_Manual.pdf#page=424).

## Příklad celých rámců v simulaci

Následující příklad dokumentuje build s blokovanou fyzickou aktivací.
Přijatá volba TPI LV sama nezapíná generátor ani nemění napájení cíle.

```text
TX 1b 01 00 02 0e 50 80 c6
RX 1b 01 00 07 0e 50 80 00 53 4d 02 01 de
TX 1b 02 00 02 0e 51 02 46
RX 1b 02 00 02 0e 51 00 44
TX 1b 03 00 04 0e 50 07 80 00 c5
RX 1b 03 00 03 0e 50 07 00 42
TX 1b 04 00 02 0e 50 01 42
RX 1b 04 00 03 0e 50 01 01 42
TX 1b 05 00 02 0e 50 02 40
RX 1b 05 00 03 0e 50 02 00 41
```

Zapojení, model a přejímka fyzických režimů jsou v dokumentech
`specification/TPI_PROGRST.md`, `specification/UPDI_LV.md` a
`specification/UPDI_HV.md` projektu firmware.
