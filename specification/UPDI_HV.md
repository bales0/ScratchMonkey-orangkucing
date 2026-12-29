# UPDI HV pro HVprog2 s ATmega32

Adaptér používá 12 V z PROGRST na HVprog2 a řízené napájení cíle
z VTG. Jeden přepínací kontakt vede na UPDI buď data PB0, nebo
impulz z PROGRST. PC1 ovládá cívku. [Schéma v KiCadu](UPDI_HV_PROGRST.kicad_sch)

## Propojení

| Konektor | Signál HVprog2 rev. 1.4 | Připojení adaptéru |
|---|---|---|
| HV_PROG.1 | DATA0/SDI, PB0, MightyCore D0, DIP 1 | Datová větev s R1 1 kΩ na klidový kontakt K1 (NC). D2 1N5817 má anodu na PB0 a katodu na +5 V programátoru. |
| HV_PROG.10 | CTRL1, PC1, MightyCore D17, DIP 23 | Výběr větve. HIGH přes R3 a Q1 sepne K1. R4 drží Q1 vypnutý při uvolněném PC1. |
| HV_PROG.18 | PROGRST, výstup MAX662A přes R9 | Anoda D1 BAT46GW. Katoda vede na pracovní kontakt K1 (NO). |
| HV_PROG.19 | VTG, výstup TC7SZ125F řízený PD5/OC1A, MightyCore D13, DIP 19 | VDD cíle. PA7/ADC7 sleduje VTG přes dělič R6/R7. |
| HV_PROG.20 | GND | Společná zem. |
| ISP.2 | Trvalá větev +5 V programátoru | Napájení cívky K1 a svorky D2. |

Společný kontakt K1 vede na UPDI cíle. R2 220 kΩ pomáhá vybít
tento uzel po skončení impulzu. Při vypnuté cívce ho K1 spojí
s PB0 přes R1. Při sepnutí rozpojí datovou větev dříve, než
spojí větev PROGRST. Pro prototyp je zakreslené 5V jazýčkové
relé Standex DIP05-1C90-51L s cívkou přibližně 25 mA,
spínané tranzistorem AO3400A. D3 1N4148 omezuje špičku
při vypnutí cívky. Spínání a návrat kontaktu se ověřují
s osazenou D3.
[Standex DIP Reed Relays](https://standexelectronics.com/wp-content/uploads/datasheet_reed_relay_DIP.pdf)

MightyCore používá variantu `standard` z `platformio.ini`.
PC1 leží mimo piny JTAG PC2–PC5. CTRL1 používají i klasické
programovací režimy. Adaptér během HVPP, HVSP a dalších
režimů odpoj. VTG napájí pouze samostatný 5V cíl. Jeho
proudovou rezervu a napětí pod zátěží je třeba změřit.
[Schéma HVprog2 rev. 1.4](HVprog2.jpg) ·
[Toshiba TC7SZ125F](https://toshiba.semicon-storage.com/info/TC7SZ125F_datasheet_en_20171221.pdf?did=20049&prodName=TC7SZ125F)

## Zdroj a ukončení impulzu

PD3 zapíná MAX662A. PD2 v HIGH sepne T1, který stáhne
PROGRST k zemi. PD2 v LOW T1 uvolní a napětí se dostane na
PROGRST přes R9 (1 kΩ). Během impulzu je datová svorka D2
od UPDI odpojená. Úbytek určuje proud přes R9 a propustný
úbytek D1. Například při 12,0 V na výstupu MAX662A, celkové
zátěži 100 µA a úbytku D1 0,2 V vychází odhad 11,7 V na
UPDI. Jde o výpočet pro zadané hodnoty, skutečný odběr
a propustný úbytek je potřeba změřit.

ATtiny1616 má aktivační práh v rozsahu 11,5–12,5 V a absolutní
maximum RESET 13 V. Výstupní specifikace MAX662A je
11,4–12,6 V za podmínek datasheetu, takže rozsahy neposkytují
garanci aktivace každého kusu. Při ukončení impulzu T1 stáhne
PROGRST. D1 se zavře a R2 vybíjí zbytkovou kapacitu na UPDI,
zatímco K1 ještě izoluje PB0. C8 na HVprog2 může zůstat
nabitý i po vypnutí MAX662A. Při zaseknutí firmware s aktivním
PD3 a uvolněným T1 obvod impulz samostatně neukončí.
[MAX662A](https://www.analog.com/media/en/technical-documentation/data-sheets/MAX662A.pdf) ·
[BAT46GW](https://assets.nexperia.com/documents/data-sheet/BAT46GW.pdf) ·
[ATtiny1616, §33.3.2.2, §37.2 a §37.8](https://ww1.microchip.com/downloads/aemDocuments/documents/MCU08/ProductDocuments/DataSheets/40001893B.pdf)

## Firmware a AVRDUDE

Profil `scratchmonkey_hvupdi` používá stávající příkazy
XPROG. AVRDUDE vybírá cíle s 12V aktivací na sdíleném
pinu UPDI a s podporovanou paměťovou geometrií. Firmware ověřuje
NVMCTRL v0 a porovnává skutečnou signaturu se třemi bajty
vybraného cíle. Integrační modely zahrnují ATtiny1616 a ATtiny202.
Parametry 07 a 81 připraví relaci. Výstupy přepíná až `ENTER`.

1. Firmware uvolní PB0, vypne VTG a drží PROGRST stažený
   přes T1. Po ověření poklesu VTG přepne K1 na PROGRST
   a zapne MAX662A. Po 10 ms zkontroluje, že VTG zůstalo nízko.
2. Zapne VTG. V okně 6 ms od zapnutí čeká na 200 µs stabilní
   úrovně dle ADC. PA7 měří VTG a náběh POR se ověří na prototypu.
3. Uvolní T1 na 500 µs a znovu stáhne PROGRST. Ponechá K1
   v poloze HV dalších 250 µs pro vybití uzlu UPDI.
4. Vypne MAX662A, vrátí K1 na PB0 a čeká 5 ms na ustálení
   kontaktu. Následuje krátký LOW na PB0 a sdílené UPDI transakce.

Firmware ověří skutečnou signaturu před zpřístupněním paměťových
zápisů. Zamčený čip se ohlásí chybou. AVRDUDE provede případné
výslovné `-e` jako běžný NVM příkaz po úspěšném vstupu.
Po ztrátě potvrzení AVRDUDE ENTER neopakuje. Při chybě nebo
ukončení jsou MAX662A i VTG vypnuté, T1 drží PROGRST u země
a PC1 je uvolněný.

`run_tests.py --updi-hv-simulation` zapíná digitální model.
Model ověřuje pořadí spínání, načasování povelů a odpověď
cíle. Výchozí sestavení ATmega32 povoluje režim. Timer2
nastaví porovnání po přibližně
500 µs. Obsluha porovnání znovu sepne T1. Pokud hlavní kód
nezaznamená ukončení do 750 µs, sám sepne T1 a vrátí timeout.
Při úplném zastavení řadiče nebo dlouhodobém zákazu přerušení
je pro zaručenou mez zapotřebí nezávislá ochrana v adaptéru.
Taková ochrana v tomto schématu chybí.

## Ověření prototypu před fyzickou aktivací

1. Bez cíle ověřit kontinuitu K1, polaritu diod a oddělení
   obou větví při přepnutí nebo výpadku napájení. Ověřit napájení
   cívky při pulzu a dobu návratu kontaktu.
2. Se zkušební zátěží změřit PROGRST, UPDI, PB0 a VTG u patice.
   Ověřit amplitudu a skutečnou délku HV impulzu 100 µs až 1 ms,
   překmit pod 13 V, čas od POR a pokles UPDI před návratem K1
   k PB0. Ověřit chování při resetu řadiče a při výpadku napájení.
3. Na známém ATtiny1616 ověřit čtení signatury, úrovně
   UPDI a spolehlivost při 38 400 baud. Zopakovat s cílem
   s konfigurací RESET a GPIO podle požadovaného použití.
