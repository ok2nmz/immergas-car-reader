# immergas-car-reader

Čtečka pro **plynové kotle Immergas** se starším termostatem **CAR** (Comando Amico Remoto) na dvou drátech.

**Není to oficiální produkt firmy Immergas.** Je to nezávislý domácí projekt, Immergas ho nevyrábí, neschvaluje ani nepodporuje.

ESP8266 poslouchá výstup přijímače
uvnitř termostatu a hodnoty ukazuje jako web, JSON a CSV. Jen čte: na linku nic nevysílá a nic nenastavuje.

Podrobnosti jsou anglicky v [README.md](README.md), popis protokolu v [PROTOCOL.md](PROTOCOL.md).

> ## ⚠️ Nejdřív si přečti
> - **Jde o plynový kotel.** Otevíráš termostat a pájíš na jeho desku, všechno na vlastní riziko.
> - **Na desce termostatu je přes 20 V.** Připojení na špatný bod zničí čtečku a možná i víc.
> - **Chyba v zapojení může zastavit topení.** Když se linka stáhne, termostat ohlásí poruchu **E31**.
> - **Před připojením čehokoli je nutné změřit, že je linka oddělená od sítě.** Nízké napětí proti zemi nestačí: linka
>   spojená s nulovým vodičem také ukáže skoro nulu. Když to neumíš bezpečně změřit, obrať se na odborníka. Odpory před
>   sítí nechrání.
> - Čtečku zapojenou k termostatu nepřipojuj přes USB k počítači.
>
> Neoficiální projekt bez vazby na Immergas a Honeywell.

**Ověřeno jen na jednom kotli a jednom termostatu** (deska Honeywell CS0164F, procesor ST62T40B). Typ kotle není ověřený ze
štítku. ESP32-C3 od 31. 12. 2026 čte živou linku a umí i dálkově nastavit teplotu v místnosti tlačítky + a − (ze stránky
i přes API), takže z termostatu dělá Wi-Fi termostat. Navíc má úsporný spánek, jeho skutečný odběr zatím není změřený; popis, schéma a zapojení jsou v [README.md](README.md#esp32-c3-lower-power-and-remote-setpoint).

## Co čte
Teplotu topné vody a venkovní teplotu, teplotu v místnosti a její nastavení, nastavení teplé vody, požadavek na topení, režim
termostatu (názvy režimů nejsou ověřené na displeji) a stav kotle (klid, topení, ohřev bojleru). Kód poruchy, plamen, výkon, tlak vody ani teplotu v bojleru neumí.

## Fotky

| | |
|---|---|
| ![Termostat CAR na zdi](docs/thermostat.jpg) Termostat CAR | ![Deska termostatu s procesorem ST62T40B](docs/board-chip.jpg) Deska uvnitř |
| ![Barevné dráty připájené na desku](docs/board-wires.jpg) Zkušební dráty pro luštění, čtečce stačí dva | ![Deska WeMos D1](docs/reader-wemos.jpg) Čtečka, WeMos D1 |
| ![Čtečka a powerbanka nad otevřeným termostatem](docs/reader-installed.jpg) První noc na powerbance | ![Web s teplotami](docs/web-values.png) Webová stránka |

![Web se sedmi bajty zprávy po bitech](docs/web-message.png)

Novější verze s ESP32-C3 na zadní straně desky termostatu a stránka s nastavením teploty (hodnoty jsou vymyšlené):

| | |
|---|---|
| ![ESP32-C3 a destička se součástkami na desce termostatu](docs/esp32-c3-installed.jpg) | ![Stránka s tlačítky minus a plus](docs/web-setpoint.png) |

![Detail ESP32-C3 a destičky](docs/esp32-c3-closeup.jpg)

**Proč ESP32-C3:** čtečka je hned za čidlem termostatu a svým teplem ho klame. ESP8266 zvedal údaj skoro o 4 °C. ESP32-C3 by měl umět
s vypnutou Wi-Fi uspat celý čip a přitom zachytit každou změnu na lince. **Tenhle spánek je zatím vypnutý**, na skutečné desce čip asi po
šesti sekundách restartoval a příčinu neznáme. Vypíná se tedy jen Wi-Fi. Zbylé zahřívání zatím není změřené.

![Schéma: ESP32-C3, vstupní dělič a dva obvody tlačítek](docs/esp32-c3-wiring.svg)

**Proč je u tranzistorů kondenzátor 1 µF:** s odporem 470 kΩ tvoří derivační článek, který pustí jen hranu. Hradlo vyskočí na 3,3 V, tlačítko
se stiskne a asi za půl sekundy se samo pustí. I kdyby se program zasekl nebo pin zůstal trvale nahoře, termostat uvidí **jeden krátký
stisk, ne trvale držené tlačítko**. Tahle ochrana nezávisí na programu, proto ho nevynechávej. Stisk mění teplotu o 0,1 °C, spolehlivě jde
200 ms stisk a 500 ms mezera (50 z 50), takže 1 °C odejde asi za 7 s.

## Zapojení

    bod 2, výstup přijímače ── 10 kΩ ───┬── vstup (ESP8266: GPIO12, ESP32-C3: GPIO3)
                                        └── 470 kΩ ── GND
    bod 1, zem desky ─────────────────────── GND

![Spodní část desky termostatu s body 1 až 8](docs/board-points.jpg)

- Připoj jen body 1 a 2. Na bodech 5 a 7 je přes 20 V.
- Oba odpory jsou nutné, bod 2 má v klidu 5 V a čip je přímo nesnese.
- Napájej čtečku z vlastního zdroje 5 V nebo z powerbanky, ne z desky termostatu.

Body jsou i na [kresbě desky](docs/board-points.svg). Kresba i [schéma](docs/bus-interface.svg) vznikly z fotek a nejsou
proměřené. Hodnota 10 kΩ běží na
živé lince a asi pětiminutová zkouška s vypnutou čtečkou prošla bez chyby. Podle výpočtu ale může na vstup pustit víc než
předepsaných 3,3 V a čtečka bez napájení může stáhnout linku a vyvolat E31. Obojímu by měl zabránit odpor 220 kΩ, ten je
zatím jen spočítaný a na živé lince nevyzkoušený. Po každé změně zapojení vypni čtečku na
několik minut a sleduj, jestli termostat nehlásí `CON` nebo `E31`.

## Napájení volným párem

Powerbanka vydrží jen dny. Pokud v kabelu ke kotli zbývají dvě volné žíly, můžou čtečku napájet.
**Naše ESP32-C3 takhle od 31. 12. 2026 běží** (dlouhodobá zkušenost chybí): samostatný zdroj 24 V DC na DIN lištu u kotle, pomalá
pojistka (v plánu 160 mA), snižující měnič nastavený asi na 5,2 V a asi 15 m volného páru. Napájení zevnitř kotle vyzkoušené není. Co ukazují návody Immergas:

| Místo v kotli (návody Victrix Zeus 20-27 a Zeus 27) | Co to je | Použít? |
|---|---|---|
| konektor X5, vývody 26 a 27 | sekundár 24 V samostatného síťového trafa (TT), tedy **střídavých** | jediný popsaný zdroj 24 V, ale je to vnitřní konektor a živí i řídicí desku |
| konektor X5, vývody 18 a 24 | napájení ventilátoru (−VB, +VB), napětí neuvedeno | ne |
| svorky 42 a 43 | sama linka termostatu | ne, každá zátěž ji ruší |
| svorky 21 a 22 | výstup pro volitelné řízení zón, druh signálu neuveden | ne, neznámé |
| svorky 36 a 37 | nakreslené bez popisu | ne, neznámé |
| svorky A a B | pomocný výstup 230 V ze sítě | ne po tenkých signálových žilách |

V kotli tedy 24 V je, ale **žádná svorka není popsaná jako výstup 24 V**. Neukazuje ji ani schéma novějšího Victrix Zeus 25/32.
**Čísla platí jen pro dva modely výše.** U 25/32 má X5 jiný účel a CAR V2 se připojuje jinam. Jestli má tuhle desku i zkoušený
kotel, ověřené není. Zdroj: návod Victrix Zeus 20-27, kap. 3.1, str. 45; italský návod Victrix Zeus 27 (1.017965), str. 21;
Victrix Zeus 25/32 (ST.003654/009), str. 82 a 83.

> **Před kteroukoli variantou**
> - Návody při použití CAR vyžadují *dvě samostatná vedení* podle předpisů o elektrické instalaci. Od čeho mají být oddělená,
>   neříkají. Zeptej se technika, jestli smí volný pár ve stejném kabelu nést napájení.
> - Před prací v kotli i na termostatu odpoj kotel od sítě. Na desce je i 230 V a vývod 25 hned vedle 26 je ochranná zem.
> - Proud v sousedním páru může linku rušit, střídavý víc než stejnosměrný. Po zapojení sleduj, jestli termostat nehlásí `CON`
>   nebo `E31`.

**Bezpečnější varianta:** certifikovaný síťový adaptér 12 nebo 24 V DC do zásuvky u kotle, z něj přes pojistku volný pár
k termostatu a tam malý snižující měnič na 5 V. Adaptér musí mít dvojitou izolaci (třída II, SELV) a výstup **nespojený** se zemí,
protože čtečka má společnou zem s linkou. Do napájení kotle se nesahá. Vadná čtečka ale pořád může stáhnout linku a zastavit
topení a kontrola izolace linky platí i tady.

**Varianta z trafa:** X5 vývody 26/27 → pomalá pojistka 250 mA *u kotle* → volný pár → usměrňovací můstek → kondenzátor
(na 100 V) → **izolovaný** měnič, vstup 18 až 75 V, výstup 5 V → čtečka.

- Měnič musí být izolovaný. Čtečka už má společnou zem s linkou. Druhá cesta přes vlastní usměrňovač by mohla zkratovat trafo
  přes usměrňovač kotle.
- Z 24 V střídavých je za usměrňovačem asi 34 V, bez zátěže i víc. Běžné snižující moduly do 28 V by shořely.
- Nejdřív změřit: střídavé, nebo stejnosměrné, napětí se zátěží a bez ní, spojení s ochrannou zemí.
- Návody neříkají, kolik výkonu trafo ještě snese. Zkrat nebo přetížení může zastavit topení.
- Práce uvnitř plynového kotle patří odborníkovi a může zrušit záruku.

## První spuštění
Připoj se k Wi-Fi `CAR-nastaveni` (heslo `carbus25`), otevři <http://192.168.4.1> a zadej svou síť. Potom funguje
<http://car-cteni.local>, data jsou na `/api/state` a `/api/historie`.

**Heslo `carbus25` je veřejně známé výchozí heslo, před překladem si ho změň** v souboru
[car_wemos.ino](firmware/car_wemos/car_wemos.ino). Web nemá heslo, nevystavuj ho do internetu.

## Zkoušky
`pip install pytest` a `pytest`, potřebují g++. Všechna data v nich jsou vymyšlená.

Licence [MIT](LICENSE), bez jakékoli záruky.
