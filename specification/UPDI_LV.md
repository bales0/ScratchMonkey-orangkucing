# UPDI LV pro HVprog2 s ATmega32

Etapa A5 implementuje UPDI LV pro tinyAVR 0/1 a megaAVR 0 s NVMCTRL v0.
Model je ověřený s ATtiny202, ATtiny1616 a ATmega4809. Pro fyzické testy
je režim dostupný v sestavení s `SMO_HVPROG2_HARDWARE_TEST`.
Samostatný návrh adaptéru popisuje [UPDI HV](UPDI_HV.md).

## Zapojení pro budoucí měření

| HV_PROG | Signál | Použití |
|---|---|---|
| 1 | DATA0 / PB0 | Obousměrná datová linka typu open-drain. Adaptér má pull-up k napětí cíle. Hodnotu pull-upu a případného sériového odporu je třeba určit měřením. |
| 19 | VTG / TC7SZ125F | Napájení cíle v kandidátním 5V režimu. PA7 sleduje VTG přes dělič. Firmware používá stávající kontrolu dobíhání napětí. |
| 20 | GND | Společná zem. |
| 18 | PROGRST | Samostatná větev bez propojení na UPDI. PD3 drží MAX662A vypnutý a PD2 drží T1 sepnutý. |

Ostatní vodiče adaptéru UPDI LV zůstávají volné. Při skončení režimu je
PB0 vstup bez interního pull-upu, Timer2 je zastavený a VTG vypnuté.
Před připojením cíle je nutné ověřit skutečné napětí na VTG a chování při
zapnutí, resetu a vypnutí ATmega32. Úroveň 3,3 V a externí napájení cíle
vyžadují samostatné ověření.

## Časování a omezení

Timer2 běží v normálním režimu s děličkou 8. Při 7,3728 MHz odpovídá
38 400 baud přesně 192 taktům CPU a 24 taktům Timeru 2 na bit. Rámec
8E2 má 12 bitů. Firmware kontroluje sudou paritu i oba stop bity a před
každou instrukcí vysílá SYNC. Po posledním přijatém bajtu časuje přechod
na TX na odhadovaný konec druhého stop bitu plus jeden nominální bit.
Horní limit čekání na začátek rámce je 5 ms, limit čekání na NVM je
100 ms. USART komunikuje s PC rychlostí 115 200 baud, VTG řídí OC1A
a Timer0 poskytuje `millis()`.

Změny úrovně TX a vzorky RX probíhají mimo přerušení. Mezi nimi firmware
sérií `SEI; NOP; CLI` připouští nejvýše jednu čekající obsluhu. Při hledání
start bitu odhaduje okamžik hrany ze středu mezi poslední vysokou
a první nízkou úrovní. Výstupní fronta USART se vyprázdní před zahájením
operace. Přijetí bajtů USART a přetečení Timeru 0 pokračují v obslužných
oknech, původní stav SREG se obnoví i při chybě. Stav s nedostupným Timerem 2
má zvláštní limit počtu průchodů čekací smyčkou.
[Pravidla přerušení ATmega32A](https://ww1.microchip.com/downloads/en/devicedoc/atmega32a-datasheet-complete-ds40002072a.pdf) · [Rozsah přenosových rychlostí UPDI](https://onlinedocs.microchip.com/oxy/GUID-BD668D46-A7E4-40CA-8B1D-4EB24BAA33C3-en-US-4/GUID-CF5938F0-7C4F-4675-A80A-AADB7762D02D.html)

Ve finálním sestavení zabere průchod sledováním start bitu 29 taktů
CPU. S nejdelší obsluhou Timeru 0 (97 taktů) je mezera 126 taktů.
Obsluha příjmu USART má maximum 77 taktů. Při původních 57 600 baud by
mezera zabírala téměř celý 128taktový bit. Nový bit má 192 taktů.

Nativní model ověřil 80 fází souběhu přerušení, souvislý a prokládaný
příjem a odchylku hodin cíle ±1 %. Cyklová simulace produkčního ELF
ověřila 160 variant příjmu, 160 rámců TX a 7 680 bajtů souběžného PC RX.
Největší odchylka vysílané hrany byla 11 taktů CPU. Model simavr 1.6
použil nastavenou délku PC znaku 640 taktů a výslovně uplatnil pravidlo
ATmega32 pro přijetí přerušení po instrukci následující za `SEI`.

Fyzická aktivace vyžaduje měření úrovní a hran na PB0, guard time
a ověření TX/RX na desce s aktivním PC UARTem. Provoz AVRDUDE se řídí
požadavkem a odpovědí STK500v2. Běžná 64B softwarová fronta sériového
příjmu omezuje množství navíc poslaných dat během blokující operace.

## Párování a diagnostika

AVRDUDE používá explicitní profil `scratchmonkey_updi`. Schopnost 08
se hlásí pouze ze sestavení host testů `run_tests.py --updi-simulation`.
Produkční AVR build nepřijme definici `SMO_UPDI_SIMULATION`. Novější typ
NVM, identifikovaný ze SIB, je odmítnut před vstupem do programovacího
režimu. Adresy přesahující 16 bitů jsou odmítnuty bez zkrácení. Zamčený
cíl vyžaduje výslovné `-e` bez `-n`, ztráta ACK ukončí příkaz s chybou.
Pravidla přenosu a statusy obsahuje [kontrakt XPROG](XPROG_CONTRACT.md).

Implementace firmware je vlastní pod BSD licencí projektu. AVRDUDE
sdílí existující funkce XPROG používané STK600 pod svou licencí.
Instrukce, paměťovou mapu a směr linky popisují zdroje Microchip.
[Aktivační příkaz KEY u ATtiny1616](https://onlinedocs.microchip.com/oxy/GUID-BD668D46-A7E4-40CA-8B1D-4EB24BAA33C3-en-US-4/GUID-686A2CEB-6147-4F35-9E39-38437B57463A.html) · [SIB u ATmega4809](https://onlinedocs.microchip.com/oxy/GUID-4E9DA219-611B-4772-B5D3-9ED908198864-en-US-16/GUID-54655471-8102-4860-9CA7-45981BDD6873.html) · [Guard time](https://onlinedocs.microchip.com/oxy/GUID-BD668D46-A7E4-40CA-8B1D-4EB24BAA33C3-en-US-4/GUID-D84F94C7-66E5-4F78-B46E-2E6F9A5CDB8F.html) · [Zápis EEPROM](https://onlinedocs.microchip.com/oxy/GUID-99385918-A7E9-4A4B-91A5-A5596F2F4829-en-US-3/GUID-3CA97B84-A0C5-42FF-900D-0722F38C9BE6.html)
