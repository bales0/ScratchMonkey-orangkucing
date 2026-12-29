# Zadání pro Codex – aktualizace ScratchMonkey a AVRDUDE, TPI LV/HV, UPDI LV/HV a regresní testy

**Datum:** 28. 12. 2026  
**Jazyk komunikace a výsledků:** čeština  
**Cíl:** jeden firmware ScratchMonkey pro stávající HVProg2 s ATmega32, společný STK500v2/XPROG backend AVRDUDE, explicitní volba protokolu a napěťového režimu, převzetí oprav upstreamu a plně reprodukovatelné automatizované testy obou projektů.

## 0. Závazný rozsah a pracovní pravidla

Toto zadání navazuje na listopadovou stabilizaci a rozšiřuje její rozsah o softwarově volené TPI LV/HV a nový UPDI LV/HV. Nejde pouze o analýzu: cílem jsou skutečné lokální změny, sestavení, automatizované testy a dokumentace. Před změnami proveď audit, poté realizuj etapy v uvedeném pořadí. Pokud se objeví nejasnost, která může způsobit HW riziko, zastav dotčenou etapu, vysvětli ji a vyžádej rozhodnutí uživatele; ostatní bezpečné práce mohou pokračovat.

- Repozitáře: A – https://github.com/bales0/ScratchMonkey-orangkucing (master); B – https://github.com/bales0/avrdude (main).
- Referenční upstreamy, pouze čtení: https://github.com/orangkucing/ScratchMonkey, https://github.com/microtherion/ScratchMonkey, https://github.com/avrdudes/avrdude.
- Zachovej existující rozpracované změny, případné kolize řeš s uživatelem. Neprováděj nucený reset, clean, přepis historie, push ani automatické publikování. Aktualizaci upstreamu proveď v oddělené integrační větvi / worktree po odsouhlasení konkrétního postupu; nikdy nepřepisuj hlavní větev. Lokální testy a buildy směřuj do oddělených výstupních adresářů.
- Neprováděj automatické připojení k fyzickému programátoru ani flash/erase/fuse/lock operace na skutečném HW. HW přejímka je samostatná, explicitně povolená; zápis firmware řídicího ATmega32 rovněž.
- Zachovej stávající PlatformIO profil hvprog2 (ATmega32, 7,3728 MHz, MightyCore standard pinout). Nezaváděj jiné řídicí MCU, bootloader, JTAG, další HW profily ani GUI. Příprava případné Avalonia nadstavby spočívá pouze v čistém CLI, libavrdude, konfiguraci a srozumitelných chybách.
- ISP, HVSP a HVPP musí zůstat kompatibilní se standardním veřejným AVRDUDE, beze změny sign-on STK500_2, pokud současný kód používá tento sign-on. Neměň ověřené HVSP sekvence, časování, GPIO ani 32B control stack bez konkrétního reprodukovatelného důkazu a nového souhlasu uživatele. Historická chyba HVSP ATtiny13 byla chyba zapojení, nikoli prokázaná chyba firmware.
- Není požadována legacy kompatibilita dřívějšího automatického výběru TPI/PDI pod stk500v2 ani starého TPI adaptéru s volbou resetovací větve. Tím není zrušena zpětná kompatibilita standardních režimů ISP/HVPP/HVSP ani ochrana běžných STK500/STK600.
- Nevytvářej druhou paralelní implementaci AVRDUDE, XPROG nebo NVM protokolů, pokud lze využít stávající backend. Nepřidávej zbytečné abstrakce, telemetrii nebo velké buffery.

## 1. Audit výchozího stavu – etapa A0

Nejdříve najdi obě místní pracovní kopie, načti pokyny AGENTS.md, git status, HEAD, větve, remote, merge-base a vlastní commity. Zaznamenej úplné SHA, datum a verze build nástrojů. Pokud chybí repozitář, schéma či nástroj, oznam konkrétní překážku; nehádej cestu. Historické referenční revize, nikoli povinný HEAD:

| Projekt | Poslední známý stav z předchozího auditu |
|---|---|
| ScratchMonkey bales0 | aac39dcb (19. 11. 2026, idle HV shutdown) |
| AVRDUDE bales0 | 9cfa10e2 (19. 11. 2026); vlastní změny mj. 3c90247d, cd794b01 |
| AVRDUDE upstream | cd9a696b (17. 12. 2026; znovu zjisti aktuální HEAD) |
| ScratchMonkey orangkucing | d5bd972e (historický základ) |
| ScratchMonkey microtherion | 6507105b (historický základ) |

Přečti v A README.md, DEVELOPMENT.md, STABILIZATION.md, doc/UPSTREAM_REVIEW.md, specification/HVprog2.jpg, specification/TPI.jpg, specification/PDI2.jpg, platformio.ini a platné HW podklady. V B přečti HVPROG2.md, src/stk500v2.c, src/stk500v2_private.h, src/jtag3_private.h, src/avrdude.conf.in, související testy a dokumentaci. Názvy se mohly změnit, ověř skutečný strom. Použij původní zadání z 18.–19. 11. 2026 jako historii, ne jako důkaz stále existujících chyb. Při rozporu má přednost toto zadání a aktuální ověřený HW/kód.

Před úpravou sestav a spusť existující testy. Pokud některý test neprojde, ulož výchozí log a minimalizuj reprodukci. Uveď seznam hotových oprav / chyb / chybějících testů. Neimplementuj znovu fungující listopadové opravy. Historická baseline sestavení A: 15 682 B Flash (47,9 % z 32 KiB), 557 B statické RAM (27,2 % z 2 KiB); nezahrnuje maximální zásobník. Přeměř aktuální stav.

## 2. Cílové CLI a kompatibilita – etapa A1 (koordinačně A+B)

Zachovej konvenci pojmenování ScratchMonkey, stávající obecné STK500 profily a zaveď explicitní profily. Současný fork má scratchmonkey jako alias stk500v2 s PM_ISP | PM_TPI | PM_PDI; tento alias je třeba rozdělit, nikoli přidat duplicitní identifikátor.

| Profil -c | Režim | PM maska | Napěťový režim |
|---|---|---|---|
| stk500v2 / scratchmonkey | ISP | PM_ISP (pro ScratchMonkey explicitně) | běžný ISP |
| stk500pp / scratchmonkey_pp | HVPP | PM_HVPP | 12 V dle datasheetu |
| stk500hvsp / scratchmonkey_hvsp | HVSP | PM_HVSP | 12 V dle datasheetu |
| scratchmonkey_tpi | TPI LV | PM_TPI | RESET 0 V po dobu relace |
| scratchmonkey_hvtpi | TPI HV | PM_TPI | RESET 12 V po dobu relace |
| scratchmonkey_pdi | PDI | PM_PDI | bez HV, ověřených 3,3 V |
| scratchmonkey_updi | UPDI LV | PM_UPDI | mezní hodnoty dle cíle, bez HV |
| scratchmonkey_hvupdi | UPDI HV | PM_UPDI | aktivační 12V impulz jen u schválených cílových typů |

Příklady (COM7 pouze příklad, bez zápisu):

    avrdude -c scratchmonkey -P COM7 -p t13 -n
    avrdude -c scratchmonkey_hvsp -P COM7 -p t13 -n
    avrdude -c scratchmonkey_tpi -P COM7 -p t10 -n
    avrdude -c scratchmonkey_hvtpi -P COM7 -p t10 -n
    avrdude -c scratchmonkey_pdi -P COM7 -p x128a4u -n
    avrdude -c scratchmonkey_updi -P COM7 -p t1616 -n
    avrdude -c scratchmonkey_hvupdi -P COM7 -p t1616 -n

Volba -c určuje protokol i LV/HV, ne pouze podporu procesoru. Jeden procesor může mít více PM režimů, ale zvolený profil je závazný. Ověř standardní CLI režimy, výpis programátorů a části, terminal mode, headless -U/-n/-e/-v a odpovídající návratové kódy. Parametr -n nezakazuje elektrickou HV aktivaci – uvedené příklady nejsou bezpečné na neověřeném zapojení.

Implementační pravidla B:

- V src/avrdude.conf.in samostatné ScratchMonkey specializované profily (např. parent / initpgm wrapper / data příznak dle aktuální architektury) sdílející společný backend; protokol a variantu předávej explicitním interním stavem, ne heuristikou podle názvu procesoru nebo substringu ID. Nepřidávej obecné stk500tpi/stk500updi aliasy, protože nejde o schopnost originálního STK500.
- Odstraň vlastní rozšíření obecného stk500v2 o TPI/PDI; běžné zařízení tím nesmí získat XPROG příkazy. Zachovej původní upstream vlastnosti jiných profilů. Alias scratchmonkey může zůstat rovnocenný ISP profilu, pokud nepřidává kolizi s upstream.
- Explicitní XPROG SETMODE + ověření odpovědi jen u ScratchMonkey XPROG a skutečných upstream XPROG zařízení. Starý firmware nemá garantovanou bezpečnou LV TPI (vždy aktivoval 12 V); nový TPI LV/HV klient bez potvrzené podpory nového kontraktu nesmí odeslat ENTER. Žádný fallback na jiný protokol, staré chování nebo HV.
- Pokud upstream nabízí -x hvupdi, zachovej jej pro upstream STK600; u ScratchMonkey nepovol, aby tento parametr potichu změnil LV profil na HV. Jednoznačně odmítnout konflikt; zdokumentovat. Žádné automatické -F obcházení elektrických omezení.
- Odliš zařízení podle vlastního profilu a ověřené schopnosti, ne vydáváním STK500_2 za STK600. Kód pro routing card, USB/JTAG obálku, STK600-only reset polarity a skutečné nastavení napětí musí zůstat správný pro příslušný HW.
- Rozšíření musí fungovat přes libavrdude i CLI, bez závislosti na interaktivních dotazech, a chyby se nesmějí hlásit jako úspěšný zápis nebo verify.

## 3. Upstream AVRDUDE – aktualizace a integrace – etapa A2

Zjisti nové commity obou upstreamů nad společným základem. U AVRDUDE upřednostni integraci aktuálního stabilního či vhodného ověřeného upstream HEAD do samostatné větve s přenesením vlastních změn B. Pokud je riziko plošné aktualizace nepřiměřené, navrhni podloženou alternativu selektivního převzetí včetně závislostí. Zaznamenej, proč byl zvolen konkrétní commit/tag. Nevyžaduj zastaralou verzi pouze proto, že na ní proběhly listopadové testy.

Minimální audit a převzetí relevantních oprav (stav ověřen na GitHubu 28. 12. 2026; před použitím znovu zkontroluj):

| Upstream | Co ověřit, převzít nebo zachovat |
|---|---|
| [PR #2254](https://github.com/avrdudes/avrdude/pull/2254) | STK600 UPDI/TPI přes XPROG. Znovupoužij rozhraní a rutiny, nikoliv USB/routing card logiku pro ScratchMonkey. Původní PR uvádí HW test ATmega4808 a ATtiny3217, nikoli ověřený HV-UPDI. |
| [39f59677](https://github.com/avrdudes/avrdude/commit/39f59677) | HVPP 256B Flash stránka: platný mode 0 není chyba; neplatná velikost má vlastní chybový návrat. Testuj 256B i neplatnou velikost. |
| [088ab440](https://github.com/avrdudes/avrdude/commit/088ab440) | Oprava změny Vtarget v XPROG režimu, správný my.lastpart. |
| [3a66715b](https://github.com/avrdudes/avrdude/commit/3a66715b) | STK600 TPI – znovuzavedení konfigurace PM_TPI a praktické zapojení resetu STK600; není důkaz nového TPI FW pro ScratchMonkey. |
| [PR #2253](https://github.com/avrdudes/avrdude/pull/2253) | Odstranění neexistující rstdisbl konfigurace m165/m169. |
| [PR #2228](https://github.com/avrdudes/avrdude/pull/2228) | POSIX EOF nesmí způsobit nekonečnou smyčku. |
| [PR #2219](https://github.com/avrdudes/avrdude/pull/2219) | Výchozí EEPROM readback 0xFF v avr_write_byte_default(). |
| [PR #2248](https://github.com/avrdudes/avrdude/pull/2248) | Zachovat upstream STK600 XMEGA JTAG, nepřidávat JTAG do ScratchMonkey. |

Prohlédni i další novinky od posledního auditu: serial/USB přenosy, ověření délky, paměťové operace, popisy MCU a pojistek, CLI/Windows UTF-8, chyby a libavrdude. Zaznamenej SHA, závislosti, konflikt s vlastními změnami, stav (již obsaženo / převzato / neaplikovatelné / odloženo) a test. Neprováděj duplicitní cherry-pick opravy již přítomné v aktuálním upstreamu.

Povinně zachovej vlastní listopadové opravy B: podmíněná detekce (nově jen u odpovídajících profilů), 512B Flash stránky dělené na 256B transportní fragmenty, správná semantika erase/load/commit, TPI config erase před fuse dle potřeby, 32bitové adresy PDI, XPROG statusy, zákaz replay write/erase po nejednoznačném ACK, přenosové limity a dřívější opravy JTAG wrapperu (rv = maxsize + 1, pokud dle aktuálního kódu stále relevantní). Nezaměň standardní upstream XPROG obálku za ScratchMonkey privátní transport. Testuj skutečné backendy, nejen nový mock.

U ScratchMonkey prohlédni změny referenčních forků, ale nepřepisuj použité SPI/Timer2 rutiny implementací pro Arduino Uno/Leonardo bez důkazu a testu. Historické patche jsou referenční, ne nový základ.

## 4. Společný kontrakt XPROG – etapa A3

Využij standardní STK500v2 rámce, CMD_XPROG_SETMODE a CMD_XPROG. Zachovej limit těla 275 B (ověř v aktuálním kódu), data READ/WRITE max 256 B a shodný status layout. Před přístupem do bufferu ověř délku, subcommand, adresu, paměťový typ a přetečení; testuj hranice, žádná reinterpretace bajtů bez ověření.

Ověřená čísla v aktuálním upstreamu AVRDUDE:

| Symbol | Hodnota | Poznámka |
|---|---:|---|
| XPRG_MODE_PDI | 0x00 | stávající |
| XPRG_MODE_JTAG | 0x01 | nepřidávat do A |
| XPRG_MODE_TPI | 0x02 | oba režimy |
| XPRG_MODE_UPDI | 0x03 | nový |
| XPRG_PARAM_NVMBASE | 0x01 | PDI |
| XPRG_PARAM_EEPPAGESIZE | 0x02 | dle cíle |
| XPRG_PARAM_NVMCMD_ADDR | 0x03 | TPI |
| XPRG_PARAM_NVMCSR_ADDR | 0x04 | TPI |
| XPRG_PARAM_FLPAGESIZE | 0x05 | náš XPRG_PARAM_FLASHPAGESIZE již má stejné číslo |
| XPRG_PARAM_NVMCMD_ADDRX | 0x06 | UPDI |
| XPRG_PARAM_12V_UPDI_ACTIVATION | 0x07 | UPDI HV |
| XPRG_PARAM_CHIP_ERASE_TO_ENTER | 0x08 | explicitně povolené odblokování |

Sjednoť symboly a ověř šířku, endianitu, okamžik nastavení parametrů a odpovědi proti src/jtag3_private.h a src/stk500v2.c v aktuálním upstreamu. Především 0x05 není důvod pro nový privátní parametr. Zkontroluj upstream paměťové typy SIB, DATA, APPL, EEPROM, FUSE, LOCKBITS, USERSIG atd. a jejich rozsahy. PDI 32bitovou adresu neomezuj na UPDI/TPI hranice.

- Pro TPI variantu použij standardní parametr jen pokud existuje doložený ekvivalent; jinak samostatný ScratchMonkey parametr (navrhni jednoznačné nekolidující číslo po auditu všech známých XPROG identifikátorů). Nezneužívej 0x07 pro TPI. Dokumentuj wire kontrakt v obou repozitářích: délka, význam, stav, jednotky, status, příklady celých paketů. TPI variantu posílej před ENTER.
- Zaveď bezpečné nedestruktivní vyjednání schopností/verze kontraktu pro nové profily, s přísnou kontrolou odpovědi; může být malý verzovaný rozšiřující příkaz/parametr po auditu nekolidujících hodnot. Legacy firmware musí bezpečně odmítnout novou variantu; samotný sign-on ani SETMODE TPI není dostačující. Standardní profily tuto výměnu nepotřebují. SETMODE/SET_PARAM nesmí aktivovat 12 V ani jiné napájení.
- Po resetu, LEAVE, abortu, expiraci a přepnutí mode nesmí přežít požadavek HV, chip erase, stará adresa NVM, page size ani rozpracovaný zápis. Vyžaduj novou volbu/parametry. Zohledni, že upstream nastavuje některé NVM parametry až po ENTER; nevyžaduj před ENTER parametry, které nejsou nutné pro bezpečné navázání linky.
- Zaveď explicitní stav relace (idle/configured/entering/active/leaving/fault či ekvivalent), vybraný protokol, vybraný LV/HV a skutečně aktivní HV. Změna protokolu/varianty u aktivní relace musí bezpečně skončit bez přímého elektrického přechodu; preferuj odmítnutí do LEAVE. Opakovaná ENTER nesmí skrytě změnit režim nebo obnovit HV povolení.
- LOCKED a CHiP_ERASE_TO_ENTER: použij aktuální upstream kódy. Automatický chip erase jen při výslovném -e / skutečně požadované destruktivní operaci podle AVRDUDE semantiky, nikdy jako důsledek pouhé inicializace nebo neúspěšného čtení signatury; žádný automatický destruktivní retry. Při chybě vrať přesný status a vypni příslušné HW zdroje, pokud je aktivní.

## 5. Hardware a TPI LV/HV – etapa A4

Uživatel potvrdil na skutečném HW elektrické chování PROGRST. Jde o potvrzení napěťových stavů, ne o potvrzení nových TPI či UPDI sekvencí.

HW podklad: původní HVProg (hvprog_05.gif, dioda z 5 V, sériový odpor kolem 1 kΩ) a HVProg2 rev. 1.4 (MAX662A, řízení SHDN, výstup při shutdown není vysokoimpedanční; nízké napětí je k dispozici přes vnitřní cestu a R9, kapacita C8 drží náboj). Neodvozuj univerzální hodnoty napětí/proudu bez zátěže; ověř konkrétní revizi, schéma a měření.

Především pro HVProg2 (ověř v SMoConfig.h a schematu):

| PD3 / SMO_HVENABLE | PD2 / SMO_HVRESET | PROGRST (HV_PROG pin 18) |
|---|---|---|
| LOW | HIGH | přibližně 0 V (clamp) |
| LOW | LOW | přibližně 5 V, závisí na zatížení a zbytkovém náboji |
| HIGH | HIGH | clamp k 0 V |
| HIGH | LOW | přibližně 12 V |

Zachovej skutečné polarity; HIGH na PD2 znamená sepnutý T1, nikoliv 12V reset. Pro původní HVProg použij tabulku až po potvrzení ekvivalentního nezávislého řízení 12V větve. Pokud původní HW nezávislý enable nemá, přiznej omezení, nepřidávej nový build ani HW změny bez souhlasu.

TPI adaptéry dříve oddělovaly RESET5V (PB4) a RESET12V (PROGRST); nový návrh obou režimů přes **jediný PROGRST**. Pro TPI použij společnou TPI datovou a hodinovou cestu z existujícího adaptéru a VTARGET/GND dle schématu. Nepřipojuj výstup PB4 k PROGRST; PB4 je zároveň hardwarový SS ATmega32, jeho bezpečný výstupní stav je nutné zajistit během SPI master. Explicitně zdokumentuj, který konektor a které pinové propojení se použije a jak upravit pouze adaptér, je-li to potřeba; nevyžaduj přepojování mezi LV/HV. Nepřepisuj schéma základní desky.

Implementuj společný TPI komunikační/NVM backend (SMoTPI.cpp) s různým vstupem a výstupem. Stávající kód TPIEnableTarget aktivuje PD3 vždy, PD2 uvolní na HV a současně dává samostatný pozitivní pulz PB4. Toto je příčina potřebného rozdělení; neduplikuj datové rutiny.

TPI LV:
- Ujisti se, že je HV zdroj deaktivovaný a zbytkové napětí vybité nebo izolované; při přechodu z HV nikdy nepouštěj residual 12 V na LV reset. Pokud nelze ověřit, udržuj clamp a odmítni LV vstup. Změř na skutečném HW čas vybití C8 do bezpečné hodnoty, i při nejmenším zatížení; nespoléhej jen na vypnutí enable nebo na ideální GPIO. Pokud bezpečná mez není prokazatelná, režim po HV podmiň samostatnou HW přejímkou / bezpečným power cyklem.
- Explicitně PD3 LOW; manipuluje se pouze PD2 pro požadovaný RESET. Zapni stabilních 5 V (ATtiny4/5/9/10 vyžadují při programování NVM 5 V), dodrž tTOUT a tRST podle příslušného datasheetu; na resetu vytvoř skutečnou požadovanou vysokou úroveň před stažením LOW, pokud to vstupní sekvence požaduje. Dřívější firmware uvádí min. 400 ns pro PB4 pulz; nespoléhej na tuto délku jako na dostačující pro PROGRST s RC. Ověř dosažení VIH, dobu nad VIH a tTOUT z datasheetu. Drž RESET 0 V po celou TPI LV relaci. TPIDATA HIGH, minimálně 16 taktů TPICLK, poté standardní TPI handshake.
- V LV nikdy neaktivuj HV enable, včetně inicializace, chyb, retry a LEAVE.

TPI HV:
- Stabilní VTARGET dle cíle, aktivace zdroje a 12 V RESET ve správném pořadí z datasheetu a stávající ověřené části TPI. Drž 12 V po celou relaci. Po tRST a min. 16 hodinových cyklech TPIDATA HIGH pokračuj stejným TPI handshake.
- Na LEAVE/abort vypni HV a zajisti clamp po dobu zbytkového náboje; uvolni datové piny/clock, napájení podle schématu a požadovaného stavu. Znovu nepouštěj 12 V. Zkontroluj TPIDisableTarget, TPITimeout, SMoAbortHV a pořadí cleanup. Nedělej plošný zásah do HVSP/HVPP.
- TPI identita, rámcování, parita, guard clocks, retry jen nemutujících operací, ohraničené čekání na NVM busy, fuse/config erase, zápis 0–1 bitů a verify zůstávají společné; oprav jen prokázané chyby.

PDI: existující 3,3V adaptér / rezistory / data a clock ponech. gVoltage=33 pouze hlásí údaj; není důkaz fyzického řízení 3,3 V. Zkontroluj VTARGET a schopnost PWM/ADC nebo externího napájení, úrovně všech signálů; nepouštěj 5 V či 12 V na 3,3V cíl. Není dovoleno použít neprokázaný regulátor jako bezpečný.

Reference TPI: Microchip ATtiny4/5/9/10, DS40002060A, §15.3.1 a tabulky časování: https://www.microchip.com/bin/mchp/product-ds.ATtiny10.pdf

## 6. UPDI LV – etapa A5

Zaveď SMoUPDI.h/.cpp a dle potřeby malé moduly fyzické vrstvy a NVM. Nevytvářej nové masivní vrstvy. Upřednostni znovupoužití veřejné implementace principů (datasheety, AVRDUDE serialupdi/libavrdude, případně kompatibilní otevřené implementace po kontrole licence). Zaznamenej původ převzatého kódu/licence. Host STK600 UPDI poskytuje XPROG příkazy, nikoli implementaci fyzické vrstvy našeho firmware.

ATmega32 má jediný HW USART používaný pro sériovou komunikaci s PC. Ověř mapování dostupných GPIO a časovačů (SPI, Timer2, PWM VTARGET, millis), navrhni SW half-duplex UART 8E2 s přesným bit timingem pro 7,3728 MHz. Výchozí rychlost 57 600 nebo 115 200 baud zvol až podle rozpočtu cyklů, limitu IRQ jitteru, měření/simulace a referencí cíle; rychlost cílového UPDI je oddělena od PC UART. Nesmí dojít ke ztrátě PC rámců, falešným timeoutům, k dlouhému vypnutí přerušení nebo konfliktu s PWM VCC. Měř nejhorší jitter, latency, guard time a stack. Nevyžaduje se maximální rychlost; spolehlivost má prioritu.

Fyzická linka: jedna obousměrná datová linka, vhodný adapter a úrovně, korektní řízení směru/Hi-Z, pull-up a případný ochranný/level-shifting obvod. GPIO nesmí bojovat s cílem; při přechodu do RX uvolni výstup. Začni 5V cíli s doloženou kompatibilitou, 3,3 V teprve s bezpečně vyřešenými oběma směry. Externě napájený cíl nesmí být zpětně napájen/přetěžován programátorem. Zdokumentuj přesné zapojení a mapování po auditu. Zvlášť ověř, že v LV režimu 12V zdroj NIKDY není aktivní.

UPDI linka: inicializace BREAK/sync 0x55, autobaud, start/stop/parita, ACK/NACK, turnaround, timeout, collision; LD/ST, LDS/STS, LDCS/STCS, REPEAT, KEY, SIB a reset/aktivace/ukončení. Implementuj jen instrukce potřebné pro programování s doloženým formátem; testuj chyby a různé délky. Nedovol nekonečné smyčky ani replay potenciálně mutujícího příkazu. Při ztrátě linky release + bezpečný stav.

UPDI NVM: identita, signatura, SIB, zjištění NVM verze, vstup do programování, busy/ready, chip/page erase podle NVM generace, Flash a EEPROM read/write/verify, fuse, lock, user row, signature/calibration, další paměti pouze dle cílového čipu. Rozliš NVM řadiče a při neznámé verzi odmítni zápis. Žádné tvrzení o univerzální podpoře rodiny, pokud chybí její NVM implementace.

Priorita: tinyAVR 0/1 a megaAVR 0 (první funkční etapa), poté tinyAVR 2 dle NVM verze. Použij aktuální per-part databázi, nvm_base, page size, offset/size, mapování pamětí a SIB; zkontroluj že host a firmware používají stejnou adresní interpretaci. Upstream STK600 XPROG UPDI je deklarován zejména jako 16bitový; nepředpokládej podporu >64KiB adresového prostoru pouze proto, že transport nese 32bitové pole. Pro veliké adresy, AVR DA/DB a další NVM generace buď implementuj a verifikuj korektní 24bitovou fyzickou adresaci a NVM operace, nebo výslovně odmítni. AVR DD/EA/EB a další HV varianty jsou rozšíření mimo povinnou první etapu; pokud lze bezpečně podporovat LV bez HW úprav, zdokumentuj jako volitelný navazující rozsah. Nikdy nezapínej 12 V plošně pro všechny UPDI čipy.

Paměť: používej existující gBody/XPROG transport, žádný druhý 512B MCU buffer, pokud jej nevyžaduje doložený algoritmus. Upřednostni využití stránkových bufferů cílového čipu, ohraničené malé bloky. Dolož linker map, .data/.bss, zásobník/-fstack-usage (včetně IRQ, nejhlubší cesty a testů). Cíl: Flash do 32 KiB, RAM do 2 KiB se zdůvodněnou rezervou, ideálně min. 256 B po odhadu nejhoršího zásobníku; neprohlašuj volnou RAM pouze odečtením statických proměnných. Pokud limit nevychází, optimalizuj nebo odlož volitelné generace NVM, neobětuj existující protokoly.

## 7. UPDI HV – etapa A6

TPI HV drží 12 V po celou relaci; UPDI HV používá pouze krátký iniciační impulz. NIKDY nepoužij TPI HV sekvenci pro UPDI. Pro ATtiny1616 je doporučený 12V impulz 100 µs až 1 ms; po odpojení HV se provede požadovaný low/handshake a sync podle datasheetu. U pinů UPDI sdílených s výstupem GPIO hrozí konflikt; vyžaduje se bezpečná power-toggle strategie dle datasheetu a ověření POR/napájení, jinak režim nepovoluj. U ATmega0 a DA/DB s dedikovaným UPDI zpravidla není HV potřeba; AVR DD používá jinou amplitudu na jiném pinu (VDD + přibližně 2 V). Posuzuj podle konkrétního datasheetu, ne pouze podle rodiny.

Současná baseboard má zdroj 12 V, ale PROGRST po disable není Hi-Z. Jediný odpor mezi PROGRST a datovým GPIO neprokazuje bezpečnost. Navrhni schéma samostatného HV-UPDI adaptéru s:
- skutečným odpojením datové větve během HV a skutečným odpojením HV/5V větve během UPDI komunikace (break-before-make),
- dimenzováním spínačů na 12 V včetně transientů, tělových diod, leakage, zbytkového náboje C8, ochrany ATmega32 a cíle a zaručených výchozích stavů při resetu,
- řízením z dostupného GPIO, doložením mapování a režimu, ověřením úrovní 5 V/3,3 V; prokazatelně bezpečný návrat na VDD, ne pouhé vypnutí měniče,
- měřením skutečného impulzu na cílovém pinu (délka nad HV prahem, amplituda, náběh, doběh) a eliminací nechtěného opakování; časovač/nezávislé omezení impulzu, ideálně hardwarový monostabilní limit, pokud nelze zaručit mez např. při zatuhnutí MCU,
- dokumentací zapojení, hodnot, maximálních stavů a manuálního testu; případně předlož vhodné varianty spínačů s datasheety, než začneš měnit HW.

Implementuj host profil, FW model, state machine a automatizované testy HV-UPDI i když fyzický adaptér zatím není vyroben. Pokud HW bezpečnost nebo přesné mapování nejsou potvrzeny, ponech fyzickou HV aktivaci blokovanou (např. compile-time opt-in / ověřená detekce adaptéru či jasná schopnost konkrétního sestavení), s jasnou chybou na hostu; neohlásit funkční HV hardware a neaktivovat výstup. Po potvrzení adaptéru má zvolený profil scratchmonkey_hvupdi provést jedinou explicitně požadovanou aktivaci a pokračovat běžným UPDI, bez automatického HV fallbacku. Lease 30 s nenahrazuje limit HV impulzu. Při abortu, watchdog/resetu, výpadku napájení či neplatném requestu musejí oba spínače do bezpečného stavu.

Reference:
- Microchip ATtiny1614/1616/1617 DS40001893B, §33.3.2.2 (12V override): https://ww1.microchip.com/downloads/aemDocuments/documents/MCU08/ProductDocuments/DataSheets/40001893B.pdf
- Rozlišení HV UPDI typů: https://onlinedocs.microchip.com/oxy/GUID-8D61C0B9-A97F-4F4D-99F8-1D7424264C2A-en-US-1/GUID-B29416BA-442A-461F-A90F-542C149DC9CC.html
- Bezpečná aktivace a power toggle: https://developerhelp.microchip.com/xwiki/bin/view/software-tools/programmers-and-debuggers/avr-updi-info/

## 8. Opravy bezpečnosti, stavů a již implementovaných protokolů – průběžně, etapa A7

- SMoXPROG::HighVoltageActive() dnes hlásí každé aktivní TPI jako HV; změň na skutečný stav. TPI LV/PDI/UPDI LV nesmí obnovovat HV lease. UPDI HV po impulzu již není trvale HV; nezávislý limit impulzu a následný bezpečný session cleanup při ztrátě linky.
- Zachovej 30 000 ms idle lease HVSP/HVPP/TPI HV (pokud audit prokáže vhodnost), obnovu pouze úplným úspěšným relevantním příkazem aktivní relace, wrap-safe millis, reset parseru při expiraci. Neprodlužuj HV pomocí SIGN_ON, neplatného/malformed příkazu či neúplného rámce; ověř původní chování a změň jen s testy. Poll mezi příkazy nechrání před nekonečnou blokující operací: všechny polling a receive smyčky musí mít vlastní odůvodněný deadline. Nové speciální ochrany UPDI/TPI nezasahují bezdůvodně do časování ISP/HVPP/HVSP.
- U každého LEAVE/abortu/timeoutu/ADC chyby/resetu a chyby během ENTER včetně částečně inicializovaných zdrojů prokaž bezpečné uvolnění SPI/Timer2, datové/řídicí piny, PWM VCC, HV disable/clamp a stav parseru. CLEAR/RESET konfigurace nesmí odpojit clamp před vybitím C8. Zvaž výchozí stav skutečného HW i během resetu AVR, nikoli jen setup().
- Fyzické ověření VTARGET, rozlišení hlášeného a skutečného napětí; odmítnutí nebezpečného nesouladu. Nezaváděj neověřené ADC prahy/analogové řízení.
- Prověř historické opravy HVPP ReadSignatureCal (neúčinný control pattern), HVPP/HVSP busy polling u čipů bez RDY/BSY, ISP value polling timeout, PDI receive/cleanup, TPI parity a XPROG parser. Jde o regresní audit, nikoliv tvrzení, že stále obsahují chybu. Pokud se závada znovu projeví, reprodukce + minimální oprava + regresní test. Čipy bez busy signálu používají předepsaná zpoždění; nesmí vzniknout falešné timeouty.
- PDI a UPDI: přesnost velikosti stránky, 256B transportní limity, 512B PDI stránky, erase/load/commit, jediný commit a bez zápisu prvního fragmentu, správné částečné stránky, ochrana proti změně adresy/protokolu při neúplné stránce. Po chybě zahodit starý buffer (na cíli i stav hostu) bez nechtěného commitu. Ověř boot/application, EEPROM, fuse/lock, CRC, user row, >64KiB zejména PDI.
- Firmware odpovědi a host: přísná délka/status, žádné implicitní success při neúspěšné verifikaci. Host neprovádí destruktivní replay při ztraceném ACK, explicitní chybu vrací volajícímu a podle možností LEAVE. U nejednoznačného zápisu/erase musí uživatel následně ověřit stav, nikoli automaticky provést operaci znovu.

## 9. Automatizované testy – povinná součást každé etapy, nikoliv až na konci

Navazuj na skutečné existující testy (zkontroluj názvy/argumenty v aktuální větvi). Původní běhy:

    python Tests/host/run_tests.py
    python Tests/host/acceptance_tests.py
    python Tests/host/avrdude_tests.py
    python ../avrdude/tests/run_stk500v2_tests.py --build-dir <build-dir> --output-dir <output-dir>
    pio run -e hvprog2
    .\Tools\BuildAvrdude.ps1

Sestav B aktuálním podporovaným CMake/toolchain (Windows MSYS2 UCRT64 a Linux podle dostupnosti), spusť jeho existující upstream sadu včetně testů konfigurace/CLI a transportu; test8 apod. spouštěj pouze proti simulátoru nebo v výslovně schváleném HW režimu. Při chybě závislosti zdokumentuj přesnou překážku, nefalšuj test. Použij stávající CI (nebo cíleně doplň jednu workflow, je-li potřeba), bez automatického flashování. Testy musí běžet reprodukovatelně lokálně i CI bez fyzického COM portu. Přidej přepínač pro cesty na zdroj a binárku A/B, deterministické timeouty, strojový výstup JSON/JUnit, celkový nenulový exit code při FAIL, archiv logů; žádné automatické mazání reálných dat. Příkazy a logy jsou součást dodávky.

### 9.1 Úrovně testování

1. **Nativní jednotkové testy FW:** skutečné handlery A překládané s mock Arduino/SPI/UART/ADC/millis; přesné sledování GPIO, pořadí, časů, stavu a datových operací. Zkoušej bitové časování s virtuálním časem i kompilací pro AVR, je-li možné simulovat cykly.
2. **Model cílového AVR:** TPI/PDI stávající modely rozšiř, doplň UPDI model fyzické linky + instrukcí + NVM pro každou deklarovanou generaci. Model stránky/busy/erase/commit/fuse/lock nesmí být jen flat byte array; samostatný page buffer a počitadlo commitů. Model ACK/NACK, parita, collision, SIB, LOCKED, reset a případné 24bit adresování.
3. **Transport B:** skutečný stk500v2.c proti virtuálním poskytovatelům serial/USB/JTAG, včetně upstream STK600, běžného STK500 a nových ScratchMonkey profilů. Ověř kompletní request/reply bajty, statusy, přepínače, délky, změny upstreamu.
4. **End-to-end A+B:** spustit reálnou novou binárku AVRDUDE s reálným přeloženým parserem/handlery A přes loopback/PTY/bridge s mock HW. Nestačí mock server vracející předem připravené OK. Standardní veřejný AVRDUDE 8.3 (historicky ověřená verze) a aktuální veřejná verze, pokud dostupná, proti A pro ISP/HVSP/HVPP; porovnej celé pakety. Pro nové režimy B. Zvlášť kontroluj, že bridge nepřesměruje na fyzický COM.
5. **Build a statika:** A skutečně pro ATmega32, B skutečně na podporovaných platformách. Ověř linker map, stack, velikosti bufferů, warningy bez schovávání, host-side ASan/UBSan pokud dostupné, fuzz rámců s pevným seed a minimální reprodukcí.
6. **HW přejímka:** pouze explicitně povolená, zvlášť reportovaná; mock ani AVR emulace nepotvrdí skutečnou amplitudu, čas průběhu zdroje nebo analogové chování.

### 9.2 Minimální testovací matice a očekávání

| ID | Scénář | Požadovaný výsledek |
|---|---|---|
| LEG-01 | Veřejný AVRDUDE + A: ISP ATtiny13 | Standardní rámce, bez XPROG/HV, read/signature/verify |
| LEG-02 | Veřejný / fork: HVSP ATtiny13, HVPP ATmega32 | Stejné ENTER/LEAVE, control stack a GPIO časování jako baseline; data a status |
| LEG-03 | Oprava upstream HVPP 256B stránky | Mode 0 platný, neplatná velikost bezpečně odmítnuta |
| LEG-04 | B: skutečné profily běžných STK500/STK600/AVRISP/JTAG wrapperů | Standardní chování, žádný ScratchMonkey privátní parametr u cizího HW |
| CLI-01 | Všech 8 ScratchMonkey profilů, platné cíle a vícero protokolů | Přesně vybraný protokol, správný PM, bez implicitního přepnutí |
| CLI-02 | Neslučitelný profil/cíl, neznámá schopnost, starý A, conflict -x | Jasná chyba před ENTER, žádné HV ani destruktivní akce |
| CLI-03 | -U read/write/verify (sim), terminal mode, headless, -n | Správné návratové kódy, žádné skryté dotazy, -n bez zápisu |
| TPI-01 | Nový LV, GPIO timeline od setup po LEAVE | PD3 nikdy HIGH, RESET dosáhne správné úrovně a je LOW při 16+ taktech a po dobu relace |
| TPI-02 | Explicitní HV, GPIO timeline | PD3 aktivní pouze v HV relaci, RESET HV po celou TPI komunikaci, bezpečné vypnutí |
| TPI-03 | HV -> LV po LEAVE/timeoutu, chyby při ENTER | Clamp, žádný nábojový glitch dle modelu, odmítnutí pokud nelze prokázat vybití |
| TPI-04 | TPI signatura, Flash, fuse/config erase, parity, NVM busy | Funkční LV/HV; špatná odpověď/timeout správný status, bez replay |
| PDI-01 | Stránky 32/64/128/256/512 B, 32bit adresy | Správná data, přesah/zarovnání odmítnuto, hranice >64 KiB |
| PDI-02 | První 256B fragment 512B stránky | Nula commitů, skutečná modelovaná Flash nezměněna; po druhém jeden commit |
| PDI-03 | Abort / výpadek mezi fragmenty, nový ENTER | Žádný starý buffer ani commit; opětovné spojení funguje |
| PDI-04 | Partial page, app/boot, EEPROM, fuse, user sig, CRC | Ověřeno proti nezávislému očekávání, ne pouze formát statusu |
| UPDI-01 | LV init, sync, SIB, handshake, parity a guard time | Korektní 8E2, žádný 12V enable ani resetovací HV |
| UPDI-02 | NVM pro každý deklarovaný typ (tiny0/1, mega0, postupně tiny2) | Flash/EEPROM, fuse, lock, chip erase, user row, verify podle datasheetu |
| UPDI-03 | Adresy kolem 0xFFFF/0x10000, unsupported NVM | Žádná tichá truncace; funkční širší adresace nebo explicitní odmítnutí před zápisem |
| UPDI-04 | LOCKED bez -e, čtení signatury, -e, ztracené ACK | Bez -e se nemaže; jediný explicitní erase, nejasný výsledek hlášen jako chyba |
| UPDI-05 | HV vyžádán, kompatibilní typ a adaptér v modelu | Datová větev izolována, HV impulz s hard limitem, HV odpojen před komunikací |
| UPDI-06 | LV/HV přechody, nekompatibilní MCU, chybějící adaptér | Bez HV fallbacku, bezpečná chyba, nevhodná amplituda není aplikována |
| UPDI-07 | NACK, špatná parita/stop, collision, target absent, busy timeout | Ohraničený timeout, přesný status, LV/Hi-Z, žádný replay |
| SAFE-01 | Malformed / oversize / 0-byte / checksum / krátký paket | Bez OOB, bez HV/napájecí akce, následný platný rámec funguje |
| SAFE-02 | HVSP/HVPP/TPI HV idle 30s, wrap millis, keepalive, dlouhá platná operace | Expirace a cleanup, žádná falešná expirace, neplatný rámec lease neobnoví |
| SAFE-03 | Změna protokolu během active, opakovaný ENTER, reset, stale parametry | Bezpečné odmítnutí/LEAVE, žádné přenesené HV či erase oprávnění |
| SAFE-04 | Timeout / výpadek hosta uprostřed HV-UPDI impulzu | Impulz omezen nezávisle na hostu; bezpečný default adaptér |
| SAFE-05 | Výpadek napájení, ADC timeout, reset/abort v každé fázi | Doložený definovaný bezpečný stav, opětovný vstup bez hard resetu kde je vhodný |
| HOST-01 | EOF, krátká/extra odpověď, chybný status, duplicitní ACK | Bez nekonečné smyčky, správné délky (vč. JTAG wrapperu), chyba není OK |
| HOST-02 | Ztracený ACK write/erase, retry read | Žádný destruktivní replay, bezpečný retry jen pro nemutující operaci |
| HOST-03 | Pojistky m165/m169, EEPROM 0xFF, lastpart/Vtarget | Opravy upstreamu přítomny a pokryty odpovídajícími testy |
| BUILD-01 | A PIO / B CMake, upstream testy, sanitizery | Bez nových varování a překročení limitů; výsledky odděleny |

Přidej systematický test všech povolených a odmítnutých přechodů mezi protokoly (včetně diferenciace TPI LV/HV a UPDI LV/HV). Test neověřuje analogovou bezpečnost, pokud mock sleduje jen GPIO. Výsledky klasifikuj BUILD / UNIT / SIMULATED / HARDWARE; výslovně SKIP HW pokud nebyl proveden. U každého testu přesný příkaz, SHA A+B+upstreamu, očekávaný/skutečný výsledek, PASS/FAIL/SKIP, log, doba; žádné přeznačení SKIP na PASS.

## 10. Manuální HW přejímka (plán, žádné automatické spuštění)

| Cíl (nebo ekvivalent) | Protokol | Účel |
|---|---|---|
| ATtiny13 | ISP / HVSP | regrese reálně funkčního zapojení |
| ATmega32/328P | ISP / HVPP podle datasheetu | protokoly a 256B page samostatně na vhodném MCU |
| ATtiny10 | TPI LV a HV | stejný PROGRST s různým režimem, fuse RSTDISBL pouze na schváleném testovacím čipu |
| ATxmega128A4U / A1 | PDI | 3,3 V, stránky a adresování nad 64 KiB |
| ATtiny1616 / 1604 | UPDI LV a 12V HV | ověřený HV-kompatibilní pin, RSTPINCFG po souhlasu |
| ATmega4809/4808 | UPDI LV | dedikované UPDI, žádná HV aktivace |
| ATtiny3227/3217 | UPDI LV (HV jen dle konkrétního datasheetu) | novější NVM generace |
| AVR128DA48 | případná následná etapa LV | wider addressing a další NVM řadič |

Nejdříve bez čipu a s vhodnou zkušební zátěží změř multimetrem/osciloskopem PROGRST, VTARGET, HV enable/clamp, doběh C8, datovou linku a clock; ověř bezpečný start i reset/power loss. Upřednostni měření na skutečném cílovém pinu s bezpečnou zátěží. U UPDI HV ověř oddělení všech větví, amplitudu a skutečnou délku HV impulzu, náběh/doběh, návrat na VDD, handshake a 8E2 bez vystavení ATmega32 12 V. Ověř i neaktivní stavy, vysoké/nízké impedance, externě napájený cíl, nevhodný adaptér. Před přechodem HV->LV změř skutečné zbytkové napětí. Teprve poté signatura/čtení, záloha Flash/EEPROM/fuse, schválené zápisy a verify na vhodných testovacích čipech. Testy odblokování/fuse/lock/erase provádět pouze po výslovném souhlasu; připrav rollback a zálohu. Žádné hromadné 12V testy na čipu s neznámou podporou.

## 11. Dokumentace a finální akceptace – etapa A8

V A aktualizuj README, DEVELOPMENT, STABILIZATION (historii zachovej), přidej dle potřeby HVProg2_TPI_UPDI.md s adaptér schématem/pinoutem, tabulkou napětí, přesným protokolem, rozlišením HW revizí a HW přejímkou. V B aktualizuj HVPROG2.md, manuál, -c a -x help a dokumentaci kompatibility. Zajisti jednotný popis XPROG kontraktu/čísla parametrů/versí v obou repozitářích. Popiš jen skutečně deklarované a otestované rodiny. Pro GUI nebude potřeba nový server: CLI + odpovídající libavrdude/databáze pojistek zůstávají dostupné, GUI se nyní nepíše.

Akceptace:
- [ ] Audit aktuálního A+B/upstreamu a baseline testy, seznam relevantních převzatých oprav a konfliktů.
- [ ] A+B buildy, všechny předchozí podporované standardní režimy regresně zelené; nezměněná ověřená HVSP sekvence.
- [ ] Přesné nové profily; žádný automatický fallback a žádné HV při LV, chybném paketu či starém firmware.
- [ ] TPI LV/HV přes PROGRST (společný adaptér bez volby větve), správné simulované sekvence a připravený HW test.
- [ ] UPDI LV s NVM operacemi pro jednotlivé skutečně implementované generace, error handling a testy.
- [ ] UPDI HV host/FW kontrakt, bezpečně navržený adaptér a fyzický výstup blokovaný do schválené přejímky, pokud HW není potvrzen; žádné neodůvodněné označení HW podpory jako hotové.
- [ ] Upstream opravy a vlastní 512B fragmentace/transport/timeouty zachovány, všechny povinné simulované kritické testy PASS; BLOCKED/SKIP zdůvodněny samostatně.
- [ ] Změřená Flash/RAM/stack rezerva a dokumentované časování.
- [ ] Všechny protokoly a rozšíření zdokumentovány, včetně omezení 12 V a různých UPDI typů napětí.
- [ ] Žádný nevyžádaný flash/chip erase/fuse ani push; nepoškozené původní pracovní změny.

Codex předá za každou etapu: stručný audit, změněné soubory s důvodem, diff --stat, výsledky testů a zbývající rizika. Závěrečný report pro A+B musí obsahovat přesné SHA, status pracovních stromů, upstream seznam, CLI příklady, strojovou testovací matici, build logy, velikosti paměti, firmware HEX/ELF a AVRDUDE binárku + odpovídající konfiguraci (pokud build úspěšný), umístění výstupů, návod k ruční HW přejímce a případné blokátory. Před vydáním navrhni sladěnou verzi firmware/AVRDUDE a samostatné commity dle etap; commit/push/release jen s výslovným souhlasem.

**Zásada dokončení:** testovací důkaz má přednost před tvrzením. Simulace je podklad pro SW správnost, nikoliv potvrzení elektrické bezpečnosti. Nevracej již opravené chyby, neodstraňuj funkční standardní režimy a nezakrývej skutečné blokátory.
