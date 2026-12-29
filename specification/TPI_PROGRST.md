# TPI LV/HV přes PROGRST na HVprog2 rev. 1.4

Výchozí sestavení ATmega32 zpřístupňuje obě varianty. Piny a časy
níže jsou podkladem pro fyzickou přejímku.

Použij zapojení větve JP2 z [TPI adaptéru](TPI.jpg) pro oba režimy.
Čísla jsou elektrické kontakty ze [schématu HVprog2](HVprog2.jpg).
Pohled na protikus je zrcadlený podle orientace konektoru.

| HV_PROG | Signál | Cílový 6pin TPI konektor |
|---:|---|---:|
| 6 | PB5/MOSI přes 510 Ω na TPIDATA | 1 |
| 7 | PB6/MISO přes vlastní odpor 510 Ω na TPIDATA | 1 |
| 8 | PB7/SCK na TPICLK | 3 |
| 18 | PROGRST na RESET | 5 |
| 19 | VTG na VCC cíle | 2 |
| 20 | GND | 6 |

Na kontaktu 4 cílového konektoru není signál. PB4/DATA4 na HV_PROG 5
se k RESET nepřipojuje. Během SPI master má PB4 funkci SS a je výstup
v úrovni HIGH. Obě varianty TPI používají stejné datové i resetovací vedení.

| PD3 | PD2 | PROGRST podle schématu a zadaného měření |
|---|---|---|
| LOW | HIGH | T1 sepnutý, RESET stažený |
| LOW | LOW | Větev v shutdownu směrem k VCC přes MAX662A a R9, závisí na zatížení a C8 |
| HIGH | HIGH | Zdroj 12 V běží, ale T1 drží RESET stažený |
| HIGH | LOW | Uvolněný RESET z větve 12 V |

PD5 řídí vstup logického bufferu TC7SZ125F přes R12/C9. TPI v modelu
požaduje plnou úroveň pro VTG a čeká na stávající kontrolu PA7.
Tento ADC sleduje VTG. Napětí na PROGRST přímým vstupem neměří.

- **LV** drží PD3 nízko, nejprve stáhne RESET a ověří pokles a vzestup
  VTG. Potom dočasně uvolní RESET, v modelu čeká 128 ms a stáhne jej
  k zemi pro celou komunikaci. Po 2 µs v modelu pošle 16 taktů s daty HIGH.
- **HV** nejprve nastaví VTG, při staženém RESET zapne PD3, v modelu
  nechá 10 ms na ustálení zdroje a uvolní RESET k 12V větvi. Po 2 µs
  pošle stejných 16 taktů. Doby od příkazů GPIO nejsou měřením doby
  nad prahem přímo na cílovém pinu.
- **LEAVE, chyba nebo ztráta HV relace** vypnou zdroj, stáhnou RESET,
  zastaví SPI, uvolní datové piny a vypnou VTG. Aktivní TPI HV má
  30s limit nečinnosti. TPI LV limit pro HV neobnovuje.
- **HV → LV** používá pevnou 10ms prodlevu před prvním uvolněním
  PROGRST. MAX662A je vypnutý a T1 drží PROGRST u země. Prodleva
  platí při každém TPI LV vstupu, takže funguje i po resetu
  řadiče. R9 (1 kΩ) a C8 (1 µF) dávají při sepnutém T1 nominální
  časovou konstantu přibližně 1 ms. Vnitřní vypínací cesta
  MAX662A k VCC vybíjení nad VCC pomáhá. Datasheet uvádí typicky
  13 ms pro pokles v jeho vlastním zapojení. Skutečné napětí
  a případné odchylky osazení ověř na desce.

Před aktivací na desce ověř pin 1, kontinuitu a oddělení PB4 od RESET.
Při samostatně schválené přejímce použij nejprve bezpečnou zátěž bez MCU.
Změř současně PROGRST, VTG, PD3 a TPI hodiny při startu, LEAVE, ztrátě
linky a resetu řadiče. Ověř napětí na RESET v LV nad požadovaným prahem,
skutečnou dobu nad prahem, průběh 12 V v HV a dobu poklesu napětí
C8 po vypnutí při nejmenším zatížení. Při HV → LV zkontroluj
PROGRST po uvolnění T1 na konci ochranné prodlevy. Fyzické
výsledky zatím nejsou k dispozici.

[Microchip ATtiny4/5/9/10, §15.3.1 a tabulky 17-4/17-9](https://www.microchip.com/bin/mchp/product-ds.ATtiny10.pdf)
· [MAX662A](https://www.analog.com/media/en/technical-documentation/data-sheets/MAX662A.pdf)
· [TC7SZ125F](https://toshiba.semicon-storage.com/ap-en/semiconductor/product/general-purpose-logic-ics/detail.TC7SZ125F.html)
