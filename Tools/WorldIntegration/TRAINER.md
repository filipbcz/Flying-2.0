# LKCTRE · Flying Trainer One

Tento návod popisuje ovládání hry. Vztahuje se na lokální let v oblasti LKCTRE. Pro skutečné létání používej příručku konkrétního letadla.

## Výběr lokality

Spusť `Tools\WorldIntegration\run_lkctre_flight.ps1`. Pokud je nainstalovaný katalog, otevře se české menu. V **Lokality** se připravují balíčky. V **Létat** vyber odlet a případně **Přidat cíl**. Hra zkontroluje i terén mezi oběma letišti. **M** ukončí let a vrátí tě do nabídky.

- **Česká Třebová (LKCTRE)** nabízí start ve vzduchu a dvě výslovně cvičné volby pro místní neověřenou plochu. U rychlého startu na dráze stiskni **I**. Ruční start otevírá let s vypnutou elektrikou a motorem.
- **Ústí nad Orlicí (LKUO)** nabízí start ve vzduchu. Zdejší balíček obsahuje výšky a ortofoto. Nemá detailní 3D letiště a ověřený povrch dráhy.
- Ve vzduchu začínáš 450 m nad referenční výškou zvoleného startu. S cílem autopilot sleduje trasu přes GPS, bez cíle drží kurz. **Z** přepne na ruční řízení. Volba cíle na zemi nastaví GPS a nechá řízení na tobě.
- Let z menu zapisuje telemetrii do `unreal\Saved\LKCTREFlight\location.csv`. Záznam `last.bin` a přehrávání `-Replay` patří přímému startu přes `-Direct` nebo `-ColdDark`.

Přímé spuštění s ručním startem z kořene integrovaného projektu po sestavení

```powershell
.\Tools\WorldIntegration\run_lkctre_flight.ps1 -ColdDark
```

Přepínač `-Direct` zachovává rychlý start klávesou **I**. Další přímý let přepíše záznam `last.bin`. Automatická kontrola používá vlastní soubory.

## Panel F7

**F7** otevře i zavře panel. Mezi stránkami přepínej čísly **1–4** nebo kliknutím na záložku. Šipky nahoru a dolů vybírají řádek, vlevo a vpravo mění hodnotu. Funguje i kolečko a kliknutí na mínus nebo plus. Při otevřeném panelu ovládají šipky nabídku a let pokračuje.

| Stránka | Co ovládáš a sleduješ |
| --- | --- |
| 1 · Engine & Power | Baterie, alternátor, přívod paliva, směs, plyn, magneta, startér, avionika, brzda, světlo, teploty, tlak oleje a proud |
| 2 · GPS / AP / COM | Mapa, cíl, automatické řízení, rádiové frekvence, hlasitost a volání |
| 3 · Load & Fuel | Pilot, spolucestující, zadní sedadla, zavazadla, doplnění nádrží, aktuální množství paliva, hmotnost, poloha těžiště a místní proudění |
| 4 · Failures | Zapnutí a zrušení každé z 11 poruch, stav napájení, paliva, motoru a navigace |

### Ruční start a odstavení ve hře

1. Na stojícím letadle s vypnutým motorem můžeš na první stránce vybrat **Cold & dark**. Startovací přepínač `-ColdDark` udělá totéž. Na třetí stránce můžeš před startem nastavit zatížení a palivo.
2. Na první stránce ponech parkovací brzdu zapnutou. Zapni **Battery master** a **Alternator**. Nastav **Fuel selector** na **BOTH**, směs na 100 % a plyn kolem 12 %. Zapni obě magneta klávesou **I**.
3. V režimu **MANUAL** drž **J** do rozběhu motoru. Můžeš také podržet myš nebo Enter na řádku Starter. Sleduj otáčky, tlak oleje a napětí. Zapni **Avionics master** pro displeje, GPS a COM. **B** přepíná parkovací brzdu.
4. Po zastavení zajisti letadlo brzdou, stáhni plyn, vypni avioniku a světla. Směs stáhni na nulu. Po doběhu motoru vypni magneta, uzavři přívod paliva, vypni alternátor a baterii. Samotné vypnutí baterie nezastaví motor běžící na magneta.

### Navigace a rádio

- **G** zobrazí mapu s letadlem uprostřed a severem nahoře. Na druhé stránce nastav **Direct to** na LKCTRE nebo jeden ze čtyř místních bodů. Čára a údaje BRG a KM ukazují směr a vzdálenost k cíli.
- **HDG + ALT** drží zadaný kurz a výšku v metrech nad mořem. **GPS + ALT** vede k vybranému bodu. **Shift** zrychlí změnu kurzu a výšky. **Z** zapíná režim HDG nebo vypíná aktivní režim. Plyn zůstává na hráči.
- Model odpojí serva při výrazném ručním zásahu, výpadku napájení, přetažení, velkém náklonu nebo při nízké rychlosti či výšce. Režim GPS se vypne při ztrátě přijímače nebo ve vzdálenosti pod 140 m od cíle. Automatické řízení nehlídá okolní terén.
- **X** prohodí aktivní a záložní frekvenci. **K** zavolá aktivní službu. **123,450 MHz** hlásí místní dráhu podle větru, **118,000 MHz** oznámí aktuální vítr, dohlednost a srážky. Oba kanály jsou fiktivní a fungují offline, s anglickým hlasem vytvořeným lokálně přes Windows SAPI. Ostatní frekvence jsou bez odpovědi.

### Zatížení, pohon a poruchy

Zatížení a množství paliva lze měnit při stání s vypnutým motorem. Vstupy pro tankování nastavují cílové litry, aktuální zbývající množství ukazuje pravý sloupec. Maximální hmotnost ve hře je 2 300 lb, přibližně 1 043 kg. Každá nádrž pojme zhruba 75,7 l využitelného paliva a panel dovolí 0 až 75 celých litrů. Volič LEFT, RIGHT, BOTH nebo OFF rozhoduje o odběru. JSBSim přepočítává podélnou i boční polohu těžiště.

Baterie má 24 V a 14 Ah, alternátor dodává podle otáček až 60 A. Záporný proud baterie znamená vybíjení. Bez napětí se zastaví i pohon klapek. Při nízkých otáčkách a vysokém odběru může baterie dodávat část proudu i se zapnutým alternátorem.

Na čtvrté stránce jsou poruchy baterie, alternátoru, napájení avioniky, každé palivové větve, mazání, chlazení, zapalování, GPS, COM a serv. Zrušení poruchy nevrátí okamžitě původní teplotu ani tlak oleje. Po těžkém poškození vypni zapalování, odstraň poruchy a nech motor vychladnout. Spotřeba, vybíjení a teploty používají čas simulace. Zrychlení hodin klávesou V mění sluneční osvětlení a s ním i termiku.

## Rozsah a ověření

Model běží v JSBSim ve 240 krocích za sekundu. Přídavné koeficienty popisují odtržení proudění, autorotaci a přízemní efekt. Odskok vzniká reakcí odpruženého podvozku. Z mapy terénu a pokryvu v rastru 12 m vychází odhad termiky nad poli a sídly i turbulence v závětří. Jde o aproximace. Vývrtky, poruchy a chování při dosednutí jsme ověřovali scénáři v simulátoru.

Pro kontrolu výkonů slouží [příručka Cessny 172N z roku 1978, oddíly 1, 5 a 7](https://www.aeroelectric.com/Reference_Docs/Cessna/cessna-poh/Cessna_172_C172N-1978-POH-S1to7-scanned.pdf). Srovnávací body zahrnují přetažení bez výkonu při 2 300 lb a 50 / 44 KCAS, stoupání poblíž 2 000 ft a cestovní rychlost 122 KTAS při 75 % výkonu v 8 000 ft. Test přetažení vyhodnocuje průchod úhlem náběhu 16° při zpomalování. Cestovní test používá bezvětří, ustálený vodorovný let a upravenou směs. Jde o vybrané srovnávací body vývojového modelu Flying Trainer One. Úplná validace konkrétního typu by vyžadovala další letová data.

```powershell
.\Tools\WorldIntegration\run_lkctre_flight.ps1 -Check -SoundCheck
```

Po změně kódu nebo dat přidej `-Build`. Skript ověří vazbu souboru `airspace.bin` na povrch, spustí zkoušky dynamiky a systémů, projde ovládání a jeho přehrání v Unrealu a porovná okruh s referenčním výpočtem. Výstupy najdeš v `unreal\Saved\LKCTREFlight`. Soubor `trainer-validation.json` obsahuje výsledky jednotlivých scénářů, `verified.json` kontrolu integrace, `input.csv` průběh ovládání a `check.csv` letový okruh. Starší záznamy mají výchozí nastavení nových systémů a po změně fyziky mohou letět po jiné trajektorii.
