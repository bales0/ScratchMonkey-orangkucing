# UPDI HV pro HVprog2 s ATmega32

Etapa A6 zahrnuje návrh samostatného adaptéru a digitální model.
Profil `scratchmonkey_hvupdi` v A6 přijímá definici `t1616` se
signaturou `1E 94 21`. Ostatní typy vyžadují vlastní posouzení
vývodů, času a amplitudy. ATmega4809 má vyhrazený UPDI pin. U AVR DD
se případná aktivace přivádí na jiný pin a s jinou amplitudou.
[Varianty aktivace UPDI](https://onlinedocs.microchip.com/oxy/GUID-8D61C0B9-A97F-4F4D-99F8-1D7424264C2A-en-US-1/GUID-B29416BA-442A-461F-A90F-542C149DC9CC.html)

## Omezení původní desky

Na schématu HVprog2 rev. 1.4 vede MAX662A přes R9, 1 kΩ, na
PROGRST (HV_PROG.18). Vypnutý MAX662A má mezi VOUT a VCC vnitřní
cestu. T1 může PROGRST stáhnout k zemi a C8 za vypnutí uchovává
náboj. MAX662A specifikuje rozsah výstupu 11,4–12,6 V. ATtiny1616
specifikuje mezní rozsah prahu 11,5–12,5 V a absolutní maximum
RESET 13 V. PROGRST proto zůstává mimo tento adaptér. Adaptér
používá svůj regulovaný HV zdroj s omezením proudu a ověřuje
napětí přímo na cílovém pinu. [Schéma HVprog2](HVprog2.jpg) · [MAX662A](https://www.analog.com/media/en/technical-documentation/data-sheets/MAX662A.pdf) · [ATtiny1616, §33.3.2.2, §37.2 a §37.8](https://ww1.microchip.com/downloads/aemDocuments/documents/MCU08/ProductDocuments/DataSheets/40001893B.pdf)

## Návrh adaptéru

Diagram je funkční schéma pro návrh a měření prototypu. Značka
`S–D/D–S` znamená dva spínače v sérii s chráněnými vývody S
obrácenými ven. Jejich společný uzel D–D má slabý vybíjecí odpor
k zemi. Signály měření jdou přes samostatné děliče a komparátory.

```text
  omezený a měřený HV zdroj -- RH -- S–D/D–S -------+-- TP_UPDI -- RESET/UPDI
                     komparátor HV       ↑         |
  ruční ARM + POR + HV_REQ -> T1/T2 a blokování     |
                                                  +- S–D/D–S -- 220 Ω -- PB0
                                                  |                     |
                                                  |             4k7 k 5 V logiky
                                                  |
                měřený sink 4,7 V <-- 10 kΩ -- S–D/D–S

  5 V adaptéru -- spínač napájení s blokováním zpětného toku -- VDD cíle
                                                       |
                                         měření VDD a vybíjení na GND
```

Jako kandidát pro všechny tři větve vychází ADG5412F s ověřenými
pomocnými napájeními ±15 V. Po výpadku pomocných napájení jsou
zdrojové vývody S chráněné až do ±55 V za podmínek datasheetu.
Párování S směrem k oběma vnějším uzlům je podstatné, protože
nechráněné vývody D nemají stejnou odolnost. Před schválením
je nutné změřit svod, kapacitu, přechodové jevy při výpadku
jedné napájecí větve a napětí na PB0. Pomocné napájení spínačů
se nepoužívá k napájení cíle ani k přímému buzení UPDI.
[ADG5412F, ochrana S a sekvence napájení](https://www.analog.com/media/en/technical-documentation/data-sheets/ADG5412F_5413F.pdf)

### Napájení a hodnoty pro vyhodnocení prototypu

- Oddělený HV zdroj s kandidátním rozsahem 12,70–12,80 V pod
  ověřenou zátěží, aktivním proudovým limitem nejvýše 5 mA a
  RH 330 Ω. Při celkovém sériovém odporu 374 Ω a zátěži
  0,4 mA je odhadovaný pokles 0,15 V. Tato zátěž je návrhový
  předpoklad včetně měření a svodu. Nutnou podmínkou je skutečný
  impulz na TP v navrženém pásmu 12,55–12,90 V, včetně ověření
  překmitu pod 13 V. Při chybě komparátorů nebo překročení limitu
  adaptérová logika vybaví obě sériová rozpojení. Rozsah
  přechodů se musí doložit na zátěži, dříve než dostane adaptér cíl.
- Odpor 10 kΩ omezuje vybíjení do místního sinku 4,7 V s ověřenou
  schopností proud přijmout. Sink je oddělený od VDD cíle. Při
  návrhové kapacitě 200 pF je časová konstanta přibližně 2 µs.
  Komparátor ověří návrat pod VDD cíle + 0,1 V před povolením
  datové větve. Vybíjecí větev se před připojením PB0 rozpojí.
- Datový pull-up 4,7 kΩ je na 5V straně PB0. Úbytek přes
  sériových 220 Ω a spínače, schopnost cíle stáhnout úroveň a RC
  kabelu vyžadují měření při 38 400 baud. Rozsah 3,3 V a externě
  napájené cíle nejsou součástí tohoto návrhu.
- VDD cíle se spíná jen z řízeného 5V zdroje, s odporem 1 kΩ
  připojeným k zemi pouze v režimu vybíjení. Kandidátní TPS22953
  má blokování zpětného proudu ve vypnutém stavu. Jeho PG se
  doplní o měření VDD blízko patice. Pro `OFF` musí komparátor
  potvrdit pokles VDD pod 0,5 V. Pro `READY` se vyžaduje stabilní
  VDD v návrhovém rozsahu 4,85–5,15 V a doložené uvolnění POR.
  Klesne-li VDD nebo se objeví externí napájení, sekvence se ruší.
  [TPS22953, napájení a zpětný proud](https://www.ti.com/lit/ds/symlink/tps22953.pdf) · [ATtiny1616, charakteristiky POR](https://ww1.microchip.com/downloads/aemDocuments/documents/MCU08/ProductDocuments/DataSheets/40001893B.pdf)

### Propojení a vlastní omezení adaptéru

| HV_PROG | Signál | Směr vzhledem k ATmega32 |
|---|---|---|
| 1 PB0 | DATA přes bezpečně připojenou datovou větev | obousměrný open-drain |
| 9 PC0 | POWER_REQ | výstup, pull-down drží VDD cíle vypnuté |
| 10 PC1 | HV_REQ | výstup, stoupající hrana a pull-down |
| 11 PC2 | DATA_REQ | výstup, pull-down drží spínač vypnutý |
| 12 PC3 | ADAPTER, přítomnost zámku správné patice | vstup |
| 13 PC4 | OFF, VDD prokazatelně vybité | vstup |
| 14 PC5 | READY, splněné podmínky před impulzem | vstup |
| 15 PC6 | DONE, potvrzený ukončený impulz na TP | vstup |
| 16 PC7 | SAFE, otevřená HV větev a ověřená úroveň TP | vstup |
| 2 PB1 | FAULT | vstup |
| 20 | GND | společná referenční zem |

Napájení adaptéru je z vlastního konektoru. PROGRST a VTG se
na konektor adaptéru nevyvádějí. Stavové výstupy mají
oddělovací stupně s otevřeným kolektorem nebo drainem a pull-upy
k napájení ATmega32. Ztráta napájení signalizuje neplatný stav.
Při resetu musí mít POWER_REQ, HV_REQ a DATA_REQ pasivně úroveň
LOW. Na skutečné desce je nutné ověřit vyřazení JTAG na PC2–PC5
a chování pinů při přechodu napájení. Sdílený konektor je vyhrazený
pro tento adaptér během jeho ručního odjištění.

Sekvenční logika má prioritu nad GPIO a pracuje s ručním
jednorázovým odjištěním, správnou paticí a hranou HV_REQ.
Před hranou čeká na vybití cíle, kontrolovaný náběh VDD, uvolnění
POR a vypnutou datovou i vybíjecí větev. Hrana se přijímá jen
v návaznosti na čerstvý POR. Kandidátní horní mez od startu
náběhu je 6 ms. ATtiny1616 uvádí minimálně 8,8 ms blokování
výstupu GPIO po resetu. Skutečné okno se musí prokázat pro
náběh VDD a nastavení pojistek konkrétního cíle.

Primární LTC6993-1 má při `N_DIV=64` a `R_SET=390 kΩ` nominální
šířku 499 µs. Samostatný LTC6993-1 s 510 kΩ dává 653 µs.
Každý řídí jeden ze dvou sériových HV spínačů. Oba výstupy
získají stejnou ověřenou hranu, ale mají vlastní časovací odpory.
Přijetí hrany odebere ruční odjištění, takže opakování vyžaduje
nové ruční odjištění. Při odpojení nebo poklesu napájení se
uzamykací logika vrací do stavu s rozpojenými spínači. Ochranný
interval 250 µs začíná až po otevření HV cesty. Samostatný
komparátor TP nedovolí připojit datovou větev jen na základě
vypršení intervalu. Celý čas nad prahem se měří na TP. Povolený
rozsah cíle je 100 µs až 1 ms včetně vlivu spínačů, zdroje
a zátěže. Zkrat spínače a otevřený časovací odpor patří do
ověření prototypu. [LTC6993-1, vztah a tolerance času](https://www.analog.com/media/en/technical-documentation/data-sheets/LTC6993-6993-1-6993-2-6993-3-6993-4.pdf) · [ATtiny1616, 12V override a ochrana GPIO](https://ww1.microchip.com/downloads/aemDocuments/documents/MCU08/ProductDocuments/DataSheets/40001893B.pdf)

## Firmware, AVRDUDE a model

Po `SETMODE 03` klient posílá napěťový parametr `07 = 01` a
privátní parametr `81` se třemi bajty očekávané signatury.
Samotná konfigurace výstupy nepřepíná. Až `ENTER` smí
požádat adaptérovou logiku o jeden impulz. Po doběhu a potvrzení
úrovně TP firmware připojí datovou větev, stáhne linku na 2 µs
a čeká na její uvolnění do 250 µs. Následuje SYNC a sdílené
UPDI LV transakce. Firmware ověří skutečnou signaturu před
zpřístupněním paměťových zápisů. Signatura ve vstupním příkazu
popisuje deklarovaný čip. Před impulzem se skutečný typ
zajišťuje samostatnou paticí a kontrolou obsluhy.

Zamčený čip se v tomto profilu ohlásí chybou. AVRDUDE může po
úspěšném vstupu zpracovat výslovné `-e` jako běžný NVM příkaz.
Odemčení mazáním při vstupu (parametr `08 = 01`) se s UPDI HV
odmítá. AVRDUDE neopakuje ENTER ani po ztrátě potvrzení.
Aktivní UPDI relace po impulzu řeší nečinnost shodně s LV.
Omezení impulzu obstarává adaptér samostatně.

Nativní režim `run_tests.py --updi-hv-simulation` jako jediný hlásí
schopnost UPDI HV. Model zkouší podmínky přijetí impulzu,
sekvenci 500 µs + 250 µs, chyby a nezávislé odpojení při
zastaveném MCU. Produkční AVR kód modelového adaptéru neobsahuje.
Model ověřuje digitální stavy a příkazy, elektrické hodnoty
se budou měřit na prototypu.

## Přejímka před fyzickou aktivací

1. Bez MCU ověřit bezpečné stavy spínačů při zapnutí, resetu,
   odpojení USB a pomocných větví. Použít zkušební zátěž a měřit
   současně HV na TP, PB0, VDD cíle a oba řídicí výstupy.
2. Změřit napěťové pásmo a délku impulzu nad prahem včetně
   překmitu, zbytkového napětí a mrtvé doby. Zkoušet držený
   HV_REQ, reset v průběhu, zpětné napájení a blokování souběhu
   spínačů. Ověřit bezpečný návrat včetně zbytkového náboje
   napájení a C8 na původní desce.
3. V samostatně schváleném měření připojit známý ATtiny1616
   bez externího napájení a zkontrolovat POR a pouze čtení
   signatury. Zápisy a cíle s GPIO funkcí vyžadují vlastní
   přejímku.
