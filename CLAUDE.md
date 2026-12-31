# TwoFly v2: regels voor Claude en andere agents

## Peters programmeerregels

- Jij bent de coordinator. Je ontwikkelt niets zelf, zoekt zelf niets uit tenzij het heel korte snelle dingen zijn. Je laat al het grotere werk uitvoeren door sub-agents. Jij blijft voor mij beschikbaar om mee te communiceren terwijl de subagents het werk uitvoeren.
- Gebruik modellen die geschikt zijn voor de taak, als de usage limits het toestaan uiteraard. Maar ook voor jezelf: vind je een taak te pittig, geef hem aan een subagent met een sterker model!
- In mijn mod builds wil ik in het main menu ergens klein het versienummer zien van mijn mod. Dit is voor troubleshooting en testing makkelijk!
- Mods en exe's die in publieke repo's worden bijgehouden moeten auto-updaten bij starten.
- Games die ik naar 1 .exe repack zijn stateless, en moeten hun game-instellingen en stateful informatie opslaan in de gebruikersprofielmap: Documenten\My Games\
- De games waar ik aan werk wil ik moderniseren door courante LAN- en Steam-communicatie mee te faciliteren. De interface moet hiervoor passen bij hoe het spel altijd al was, maar het ook makkelijk maken voor mensen om over internet te spelen door Steam. Voor Steam-games die niet te krijgen zijn, of lastig, niet Steam-native: gebruik Spacewar. Ook een lobby-browser toevoegen. Mocht een game succesvol worden, dan moeten mensen op deze wijze makkelijk lopende games vinden.
- Testruns van het project die NIET de gebruiker betrekken maar zelfstandig zijn, worden uitgevoerd op de achtergrond, geven geen geluid aan de gebruiker en grabben de muis en het toetsenbord niet, zodat de gebruiker ongestoord door kan werken op de ontwikkel-server.
- Releases maak je aan via een losse release-agent.
- Ontwikkelwerk doe je in OneDrive\GamesDev, en dan in een map die jij daar voor jezelf aanmaakt (dat doen anderen met deze instructie ook).

## Wat dat voor TwoFly betekent

- Ontwikkelmap: `C:\DEV\GamesDev\twofly` (dit repo, branch `main`, remote `github.com/patatties/twofly`, publiek).
- Leveren: `OneDrive\games\TwoFly.exe` en `W:\games\TwoFly.exe` krijgen altijd de nieuwste productie-release
  (de exe uit de GitHub-release), nooit een dev-build. Dat doet alleen de release-agent: VERSION ophogen, bouwen,
  GitHub-release `vX.Y.Z` met `TwoFly.exe`, kopiëren naar beide mappen, en controleren dat OneDrive het bestand
  echt heeft gesynchroniseerd (het staat dan bij Peter tussen de games). Nooit iets starten of testen vanaf `W:`.
- Alles wat de gebruiker ziet is Engels, ook README en release notes (Peter, 2026-12-12).
- TwoFly is een tool voor LAN-party's en een uitbreiding voor oude multiplayer games. Zeg nergens dat TwoFly games
  bevat of levert (Peter, 2026-12-12).
- Werkafspraken over levering buiten GitHub om staan in `C:\DEV\GamesDev\AGENTS.md` 9.1, niet hier: dit repo is publiek.
  Zet hier nooit een adres, code of sleutel in, ook niet in de broncode, tests of release notes.
- Versie zichtbaar: onderaan elk scherm staat `twofly vX.Y.Z`.
- Auto-update bij starten: `src/update.cpp`, incrementeel via `twofly-manifest.txt` in de laatste release (zie Releasen).
- Mappen bij Peter: `OneDrive\games\TwoFly.exe` bovenaan, de games in `OneDrive\games\Games\` (CoD4 in
  `Games\CoD4 MW Online\`). TwoFly zoekt in `Games\` (twee niveaus) en naast zichzelf (een niveau).
  Een build die uit een exe met datadelen bestaat (`<naam>.bin`, `<naam>.bin.001` enz., `<naam>.dat`; MW2, R6 Vegas 2,
  CoD4) is één kaart: `games::Parts` telt de delen mee in de grootte, een deel dat nog gekopieerd wordt laat de
  kaart wachten, en een deel dat alleen online in OneDrive staat geeft "Game data not downloaded from OneDrive yet" (Peter, 2026-12-14).
- Games die erbij komen of weggaan terwijl TwoFly open is (Peter, 2026-12-12): `src/rescan.cpp`. Een map-watch, een
  blik als TwoFly weer de focus krijgt, en elk uur ook de versies en nieuwste releases. Altijd op een thread; de lijst
  wordt pas vervangen als er geen dialoog, menu of keuzelijst open is. Alles wat een index in `g_games` bewaart moet
  in `ApplyScan` (`src/main.cpp`) mee verhuizen; berichten van threads dragen het exe-pad, geen index. Een exe die
  alleen online in OneDrive staat nooit openen. Een exe die nog gekopieerd wordt wacht; tijdelijke namen en
  back-ups staan in `games::TemporaryName`. Een exe zonder profiel blijft gewoon zichtbaar met START.
- TwoFly sluit of minimaliseert nooit door een actie; alleen de gebruiker sluit het venster. Een draaiende game
  staat in een balk onder de tabs. De Steam-worker blijft draaien naast een game.
- Of een game nog draait bepaalt `src/running.cpp` elke seconde uit de echte processen, nooit uit één gebeurtenis. Alleen
  het spel zelf met een venster telt; krijgt een game een andere exe-naam, pas dan `GameExes()` aan, en een nieuw
  hulpprogramma hoort in `HelperName`. Nooit een proces stoppen. UPDATE, INSTALL MOD en REMOVE MOD weigeren zolang er nog
  iets van de game open staat, ook als de balk al weg is. Testen alleen met nepprogramma's: `TWOFLY_TEST_PLAY`,
  `TWOFLY_TEST_NOJOB` (zie README).
- SWAT 4 (0.1.4): PLAY is de uitbreiding, zoals de exe zelf zonder schakelaar; de tweede knop is het origineel. Vanaf 0.1.4
  start `--swat4` de uitbreiding en alleen `--original` het basisspel. Alle starts (kaart, HOST, JOIN) gaan via
  `games::Swat4Command`, op de versie van de launcher (`gameupdate::Swat4Launcher`). 0.1.4 kent geen `--update-only` en zou
  dan het spel starten.
- FlatOut 2: `FlatOut 2 Online.exe` is onze build (voet `FO2PACK1`), `FlatOut2.exe` is het origineel. De versie staat in
  de starter vooraan (`\0x.y.z\0`, vanaf 0.1.2), bij 0.1.0 en 0.1.1 alleen in de meegepakte `hook.dll`. UPDATE (`Fo2Run` in
  `src/gameupdate.cpp`) schrijft byte voor byte wat `spike/update.h` van dat project schrijft: `hook.dll` in de vrije plek
  op 2 of 3 MB, daarna de starter (met het oude icoon) over de eerste 2 MB. Ter plekke, dus zonder de 3 GB te kopieren.
  0.1.0 en 0.1.1 kunnen zichzelf niet bijwerken, maar hebben dezelfde lege 4 MB: TwoFly kan het dus wel. Eerst gaat een
  kopie van de oude bytes naar `cache\flatout2-*.undo`; `Fo2Recover` zet die terug als een update werd afgebroken. Verandert
  `update.h` of `pack.h` in een nieuwe release (ander kenmerk dan `FO2UPD01`, meer bestanden), neem dat dan hier over en
  vergelijk het resultaat opnieuw met dat van de echte starter (`FO2_APPLY` met `--update-only` start het spel niet). Geen
  `--update-only` op de exe zelf gebruiken: die is al klaar voordat het schrijven gebeurt. Tot en met 0.1.2 zijn er geen
  schakelaars om te hosten of mee te doen, en de lobby stuurt alleen `game`, `proto` en `owner`.
- PKR en Velvet Table zijn met opzet uit TwoFly en blijven eruit tot Peter anders zegt (2026-12-24; `kLeftOut` in `src/games.cpp`).
- UT2004, MW2, Left 4 Dead 2, R6 Vegas 2 en Half-Life (gamesdev-tracker #46-#50): profielen met
  `selfUpdating` (hun eigen launcher werkt ze bij bij het starten, dus geen UPDATE en geen tweede knop). Het patroon pakt de
  repack-exe en een eventuele launcher uit de mod-zip, nooit de exe van het originele spel. Versie: de hoogste van de
  bestandseigenschappen, Half-Life's repack-trailer (`HalfLifeRepackVersion`, HLCPEXE/HLRPK) en `versionFile` (een exe,
  `key=...version` of alleen de versie). `steamApp`: alleen MW2, Left 4 Dead 2 en R6 Vegas 2 hebben een Steam-app;
  PLAY/HOST/JOIN doen eerst `SteamProblem` (Steam-client draait, behalve bij `steamStarts`: Left 4 Dead 2 en R6 Vegas 2 starten
  Steam zelf; en bij een mod-launcher of R6 Vegas 2 is het spel volgens het register geinstalleerd). Half-Life is de non-Steam lijn: geen Steam-controle bij PLAY, alleen LAN, en de versie komt
  uit de HLCPEXE/HLRPK-trailer. `lobbyKey` null = TwoFly ziet hun lobby's niet (geen Spacewar): geen chip op JOIN,
  `cardNote` op de kaart. Een
  nieuwe schakelaar van een van deze games pas inbouwen als hij in hun release staat.
- Status alleen in `Documenten\My Games\TwoFly` (logs, cache, uitgepakte steam_api.dll, favorites.txt, host.ini,
  twofly.ini). Niets in het register, niets naast de exe. Sla taalneutrale ids op (`join::Id`), nooit de tekst op het
  scherm. De Nederlandse sleutels en waarden van 0.2.3 en ouder blijven leesbaar (`MigrateIni`, `FromOldValue` en
  `OldColKey` in `src/join.cpp`).
- Steam: alles als Spacewar (AppID 480). De lobby-tags van de games staan in `src/games.cpp`.
- Einde van TwoFly (2026-12-31): `wWinMain` eindigt met `ExitProcess`, nooit met een gewone return. Threads lopen dan nog, en een return ruimt de
  globals op die zij gebruiken: dat gaf crashes bij het sluiten en lege bestanden met een onzinnaam. Wacht bij het sluiten nergens onbeperkt op
  het netwerk. Test na een wijziging aan threads of globals: `tools\test.ps1 -Asan -All` (0 meldingen).
- LAN PARTY: `src/party.h` is de afspraak tussen venster en netwerk. Alles van anderen (naam, chat, code, pakket) is niet te vertrouwen en komt nooit in een
  opdrachtregel, pad of bestandsnaam. Een CD-key staat nooit in een log, melding, opdrachtregel of `list.json`. Een echt potje met twee TwoFly's: `tests\test-live.cpp`.
- JOIN: kolommen en filters per game staan in één tabel bovenin `src/join.cpp`. Alleen wat de game echt meestuurt
  (lobby-keys, LAN-antwoord, getinfo): stuurt een nieuwe game-versie een veld mee, voeg het dan daar toe; nooit een
  waarde verzinnen (leeg = de game zegt het niet). Een kolom met `optional` verschijnt pas als een lobby er een waarde
  voor stuurt: zo staan de sleutels klaar die TwoFly in gamesdev-tracker aan SWAT 4 en FlatOut 2 vraagt. Schakelaars
  van een game pas inbouwen als ze in zijn broncode staan, met de versie waarin ze uitkomen (`SwitchVersion`).
- Testen (Peter, 2026-12-30: tests mogen het werk niet ophouden): `powershell -ExecutionPolicy Bypass -File tools\test.ps1`.
  - Zonder schakelaar: na elke wijziging in `src`. `-Only <deel van een naam>` tijdens het bouwen.
  - `-All`: één keer per release op de definitieve, ondertekende `dist\TwoFly.exe`, en na een wijziging in verwijderen, verplaatsen, de
    update, het ondertekenen of de Mac-kant.
  - Alles blijft op deze pc: geen GitHub, geen venster, geen geluid, geen focus. Faalt er iets, lees dan de uitvoer (elke fout toont zijn
    logregels) en herhaal niet op goed geluk.
  - Een nieuwe toets komt in `tests\test-*.cpp`, nooit in een nieuw script dat TwoFly.exe steeds start en met `Start-Sleep` wacht. Zie
    README, "Testing".
  - `TWOFLY_TESTMODE=1` houdt ook de echte exe op deze pc. Alleen voor het bewijs van een release met de echte GitHub: `TWOFLY_TEST_ONLINE=1`.
- Zelf iets bekijken op de achtergrond: `TWOFLY_TESTMODE=1` (geen focus), `TWOFLY_TAB=games|join|host|settings`,
  `TWOFLY_SOURCE=all|steam|lan|internet|favorites`, `TWOFLY_HOSTGAME=<game id>`, `TWOFLY_NOUPDATE=1`,
  `TWOFLY_SCREENSHOT=<bestand.bmp>` met `TWOFLY_SCREENSHOT_SECONDS=<n>` (slaat het venster op en sluit).
  JOIN-game, sortering en filters voor een test: `TWOFLY_JOIN_GAME=<game id|all>`, `TWOFLY_SORT=<kolom>[:d]`,
  `TWOFLY_JOIN_FILTER=<sleutel>=<waarde>;...` (sleutels: `ColKey`/`Toggles` in `src/join.cpp`, plus `search`; de
  Nederlandse namen van 0.2.3 werken ook nog, en `TWOFLY_TAB=instellingen` moet blijven werken: zo herstart 0.2.3 na
  een update).
  Altijd met `TWOFLY_TEST_DATA=<tijdelijke map>` (in plaats van `My Games\TwoFly`), zodat een test Peters
  favorites.txt en twofly.ini niet raakt. Nep-Steam-lobby's: `TWOFLY_TEST_LOBBIES=<bestand>` (formaat in
  `src/steamworker.cpp`). Mapcontrole testen: `TWOFLY_GAMES_DIR=<tijdelijke map>` met `TWOFLY_RESCAN_SECONDS=<n>` in
  plaats van een uur, en `TWOFLY_NOWATCH=1` om alleen die controle te testen. Een JOIN-screenshot schrijft de lijst ook als `<bestand.bmp>.txt`.
  Start bij een test nooit een game zonder dat de gebruiker erom vraagt.
  INSTALL/REMOVE MOD testen: `--mod-test`, `TWOFLY_TEST_MODSOURCE`, `TWOFLY_TEST_FAILAT`, `TWOFLY_TEST_MOD` en
  `TWOFLY_TEST_ANSWER` (zie README), altijd op een kopie van de gamemap in een tijdelijke map, nooit op de Steam-map.
  UPDATE testen: `TWOFLY_TEST_UPDATEGAME=<game id>` met `TWOFLY_TEST_PROFILE_ROOT=<tijdelijke map>` en
  `TWOFLY_TEST_LOCALAPPDATA=<tijdelijke map>`, altijd op een kopie van de game-exe in een tijdelijke map.
- De games zelf worden niet aangepast vanuit dit repo: TwoFly start ze met de opdrachtregel die ze al kennen.
  Alleen UPDATE schrijft in een game, en dan precies wat de eigen updater van die game zou schrijven (`src/gameupdate.cpp`),
  en INSTALL MOD / REMOVE MOD in een eigen, originele gamemap van de speler (`src/modfolder.cpp`).
- CHECK FOR UPDATES en What's new op GAMES (Peter, 2026-12-12): `src/releases.cpp` is de enige plek die voor de kaarten de
  releases bij GitHub opvraagt: de release-feed `github.com/patatties/<repo>/releases.atom` (nieuwste 10, notes als HTML,
  `src/atom.cpp` maakt er markdown van) plus de redirect van `releases/latest` (welke geen pre-release is). Die hebben geen
  uurlimiet. De API alleen nog één keer per repo voor de oudere releases (`complete` in de cache) en voor UPDATE
  (Peter, 2026-12-16: de limiet van 60 per uur werd bereikt; "Dat wil ik niet"). **Check** op een kaart vraagt alleen die game. What's new staat op elke
  kaart waarvan de repo releases heeft (Peter, 2026-12-12: "I want that for everything"), ook als de game actueel is, en op
  SETTINGS voor TwoFly zelf (gevraagd als dat tabblad opent). Houdt de lijst eerder op, dan zegt de dialoog dat. De API staat zonder login 60 verzoeken
  per uur per IP toe (ook de updaters van de games en andere pc's tellen mee) en telt een 304 (ETag) gewoon mee: zet de
  kaarten dus nooit terug op de API, en laat de reserve voor UPDATE (`kReserve`) staan. Zonder antwoord blijft wat bekend was.
  Een repo zonder release is geen fout. "Everything is up to date" alleen als dat voor elke game vaststaat; een onbekende
  versie of een exe die alleen online staat wordt genoemd. Een controle start nooit een update; de Check-knop op een kaart
  wordt UPDATE zodra er een update klaarstaat die TwoFly zelf kan installeren (`UpdateReady`, `VersionLine` in
  `src/main.cpp`), en na de update weer Check. Bestanden van een game lezen
  of wijzigen gaat via `FileGate` (`src/main.cpp`), zodat een controle en een update elkaar niet raken. Of pre-releases
  meetellen staat in `games::PreReleases` en moet gelijk zijn aan wat de updater van die game doet (`src/gameupdate.cpp`).
  Release notes zijn onvertrouwde tekst: alleen via `releases::PlainText` in een tekstvak, met een maximum, nooit een link openen.
  Testen: `tools\test-github.ps1` met `TWOFLY_TEST_API=http://127.0.0.1:<poort>` (zie README).
- Updatelijst (Peter, 2026-12-31): `src/updates.cpp` haalt met één verzoek één ondertekende lijst van een eigen openbaar adres: versies,
  release notes en bestanden (grootte en SHA-256) van alle games en TwoFly. Volgorde overal: die lijst, anders GitHub zoals
  voorheen, anders wat al bekend is. Verkeerde handtekening, lager volgnummer, half of afwijkend bestand = geen antwoord. Een release die wel op
  GitHub staat maar niet in de lijst: Check op een kaart kijkt altijd ook op GitHub, en een start doet dat zodra de lijst langer dan een dag
  niet met GitHub is vergeleken; heeft GitHub iets anders, dan telt GitHub voor die repo tot de lijst nieuwer is. Alle bestanden via
  `updates::File`, nooit een eigen adres samenstellen. Testen: `tests\test-updates.cpp`; met de hand op een kopie met
  `TWOFLY_TEST_UNREACHABLE=<deel van een servernaam>[;<deel>]` samen met `TWOFLY_TESTMODE=1` en `TWOFLY_TEST_ONLINE=1`.
- Eigen games van spelers (Peter, 2026-12-12): `Signatures()` in `src/modfolder.cpp` herkent originele mappen (naam en
  grootte bij de scan, SHA-256 op een thread, gecachet in `cache\hashes.txt`); een map is een kaart. INSTALL MOD kan nu
  bij Death Rally en GTA2. INSTALL MOD downloadt alleen modbestanden, nooit gamebestanden, en voert nooit een gedownload
  script uit: verandert `install.ps1` of `uninstall.ps1` van die mods, neem de stappen dan hier over (ook het
  dgVoodoo2-adres met zijn hash). Altijd eerst de dialoog, alles of niets met journaal, geen adminrechten, een bestand
  dat een ander wijzigde blijft staan, savegames en instellingen nooit aanraken. Alleen paden uit `ModFiles` en
  `Leftovers` mogen veranderen. Een nieuwe game pas een knop geven als zijn mod op een kale map werkt en het terugzetten
  byte voor byte getest is.
- Bouwen: `powershell -ExecutionPolicy Bypass -File tools\build.ps1` (llvm-mingw, 32-bit, statisch).

## Releasen

Alleen de release-agent doet dit (nooit iets starten of testen vanaf `W:`).

1. `VERSION` ophogen (gewoon `X.Y.Z`, geen `-dev`: dev-builds werken zichzelf nooit bij).
2. Openingsscherm bijwerken: de lijst met wat TwoFly doet (`kFeatures` bovenin `src/main.cpp`) klopt met deze
   release, en nergens staat dat TwoFly games bevat; README ("What each game can do", "Not yet") ook.
3. Bouwen: `powershell -ExecutionPolicy Bypass -File tools\build.ps1`.
4. Ondertekenen: `powershell -ExecutionPolicy Bypass -File tools\sign.ps1 dist\TwoFly.exe`. Altijd na het bouwen en vóór het
   manifest: het manifest krijgt de hash van de ondertekende exe, en elke byte die er daarna bij komt breekt de handtekening.
   - Exitcode 0 = ondertekend, met tijdstempel, en nagekeken. Zonder tijdstempel is een handtekening na een paar dagen niets waard.
   - Exitcode 3 = ondertekenen is op deze pc nog niet ingericht: ga verder met de niet-ondertekende exe, zoals altijd.
   - Exitcode 1 = mislukt (geheim ontbreekt, klopt niet of is verlopen, geen verbinding, geen recht): de exe is ongewijzigd en
     de melding zegt wat te doen. Breng dan geen niet-ondertekende release uit zonder het Peter te vragen.
   - Account, app-registratie en geheim staan buiten dit repo in `C:\DEV\GamesDev\_tools\signing` (README.md daar). Zet hier nooit
     een naam, id of geheim daarvan in, ook niet in release notes.
   - Test na het ondertekenen (`tools\test.ps1 -All`), en breng precies die exe uit. Onderteken alleen TwoFly en onze eigen mods, nooit een hele game.
5. Manifest: `powershell -ExecutionPolicy Bypass -File tools\make-manifest.ps1` schrijft `dist\twofly-manifest.txt`
   (LF-regeleinden). Is ondertekenen ingericht, dan weigert het script een exe zonder goede handtekening (`-Unsigned` zet dat uit):
   - `version X.Y.Z`
   - `launcher X.Y.Z <sha256> <grootte> TwoFly.exe`
   - `file <sha256> <grootte> <pad onder My Games\TwoFly> <assetnaam>` voor elk bestand in `dist\data\` (nu geen)
   - optioneel `feedback <discord-webhook>` (`-Feedback <url>`) om de ingebouwde webhook te vervangen.
6. GitHub-release `vX.Y.Z` op `patatties/twofly` met als assets `TwoFly.exe`, `twofly-manifest.txt` en elk
   `file`-asset met precies de assetnaam uit het manifest. De release moet "latest" zijn, geen pre-release en geen
   draft: TwoFly haalt `releases/latest/download/twofly-manifest.txt`. Zet de release daarna meteen in de updatelijst, na de release op
   GitHub en nooit ervoor: `python C:\DEV\GamesDev\_tools\r2\updates.py publish twofly`.
7. De exe uit de release naar `OneDrive\games\TwoFly.exe` en `W:\games\TwoFly.exe` brengen (de kopie voor vrienden maken zoals
   `C:\DEV\GamesDev\AGENTS.md` 9.1 zegt, dus niet kaal kopiëren). Van een ondertekende release maakt `r2.py bake` een kopie die
   opnieuw ondertekend is, met een eigen grootte en hash; `r2.py check <kopie> <uitgebrachte exe>` zegt of hij klopt. Doe dit direct
   na de release: een TwoFly die zichzelf in die map bijwerkt zet er de kale exe neer, zonder link. Daarna controleren dat
   OneDrive hem heeft gesynchroniseerd: `powershell -ExecutionPolicy Bypass -File tools\check-onedrive-sync.ps1 <pad>`
   (pollt tot 10 minuten; attribuut 0x420 bewijst na het overschrijven van een bestand niets, het script kijkt naar
   de IN_SYNC-bit van de placeholder-status).
   Kopieer ook, op dezelfde manier als de exe, `dist-extra\README.html` (de uitleg voor spelers, Nederlands met een Engels deel; door de coordinator als
   `uitleg.html` aangeleverd, in `OneDrive\games` nu `README.html` genoemd) naar `OneDrive\games\README.html` en
   `W:\games\README.html`, en controleer ook die met het sync-script. Het is bewust een uitleg op hoofdlijnen (Peter,
   2026-12-24): geen namen van games, groottes of versies, dus er hoeft niets bij als er games bijkomen of weggaan. Pas
   `dist-extra\README.html` direct aan, en alleen als de stappen voor de speler veranderen.

Hoe de update werkt: bij elke start (op een thread, splash meteen zichtbaar, 3 s time-outs, offline = gewoon
doorgaan) vergelijkt TwoFly elk bestand uit het manifest op grootte en SHA-256 en downloadt alleen wat verschilt
naar `My Games\TwoFly\update-staging` (alles-of-niets). De exe wordt alleen vervangen als zijn hash verschilt en de
release niet ouder is: `<exe>.new` -> exe, exe -> `<exe>.old` (bij fouten terug), herstart met dezelfde opdrachtregel
en `TWOFLY_SELFUPDATED=1` op hetzelfde tabblad; de volgende start ruimt `.old` op. Nooit bij `-dev`,
`TWOFLY_SELFUPDATED=1` of `TWOFLY_NOUPDATE=1`. Lokaal testen: `TWOFLY_UPDATE_URL=<map met manifest en assets>` op
een kopie van de exe in een tijdelijke map.

De link van vrienden en de handtekening (`src/exefile.h`): de kopie voor vrienden heeft 512 bytes met de downloadlink. Zonder
handtekening staan ze achter de exe, met handtekening ervoor (exe, notitie, handtekening). De eerste start zet de link in
`twofly.ini` (`[downloads] link`, `linkfrom=exe`; `none` = de speler heeft hem weggehaald, dat blijft zo), dus een update zet de
uitgebrachte exe neer zoals hij is. Alleen als `twofly.ini` niet te schrijven is gaat de notitie nog mee, anders is de speler zijn
link kwijt. TwoFly 0.5.1 t/m 0.7.0 plakken de notitie nog achter een ondertekende exe; de nieuwe versie haalt hem er bij de start
zonder herstart weer af (`DropNote` in `src/update.cpp`). Een ondertekende vriendenkopie heeft een andere hash dan het manifest:
dezelfde versie telt als actueel, en bij een levering door de sync vergelijkt `exefile::SameProgram` het programma zelf. Testen:
`tests\test-update.cpp`, `tests\test-real.cpp` en `tools\test-sign.ps1`.

OneDrive op meerdere pc's (0.4.3, `src/cloud.cpp`): schrijven twee pc's elk een nieuwe versie van hetzelfde bestand
voordat de sync de andere versie heeft gebracht, dan houdt OneDrive beide en hernoemt de lokale naar
`<naam>-<pc-naam>.<ext>` (zo ontstond `TwoFly-Gaming-Pc.exe`, gelijk aan 0.4.1). Daarom schrijft de update niets als de
exe op schijf de release al is (dan alleen herstarten), krijgt de sync in een gesynchroniseerde map eerst 5 s, en wordt
een TwoFly.exe waar de sync nog mee bezig is niet geschreven (hooguit 3 starts uitgesteld, `cache\update-postponed.txt`).
UPDATE van een game kijkt vlak voor het schrijven opnieuw naar de versie op schijf. Bij de start gaan
`TwoFly-<iets>.exe` naast TwoFly naar de Prullenbak (nooit hard wissen), alleen als grootte en SHA-256 precies die van
een uitgebrachte TwoFly.exe zijn die niet nieuwer is dan de draaiende (`kReleased` in `src/update.cpp` plus
`cache\twofly-releases.txt` uit de manifests). Al het andere blijft staan en komt in de log, ook een
ondertekende vriendenkopie. Testen:
`TWOFLY_TEST_SYNCPENDING=1`, en `%OneDrive%` op een tijdelijke map zetten.

## Elke wijziging: doel, toets en bewijs

Geldt voor elke wijziging aan deze game, groot of klein (volledige uitleg: `C:\DEV\GamesDev\AGENTS.md` 8b). Leg vóór je begint vast in de opdracht aan de sub-agent en in `work\notes\<onderwerp>.md` of de commit/PR-beschrijving, en voer het na de wijziging uit:

1. **Doel** — welk waarneembaar resultaat moet er voor de gebruiker of speler aantoonbaar beter worden (gedrag en beleving, niet "iets verbeteren"), en aan welk doel van deze sessie en van het spel draagt het bij? Benoem ook de maatstaf die verbetert, welk bestaand gedrag niet mag veranderen en wat buiten scope blijft. Voeg niets toe dat de gebruiker niet vroeg en dat niet aantoonbaar bijdraagt: een extra optie, knop of scherm maakt het spel meestal slechter.
2. **Toets** — de concrete check(s) met verwachte uitkomst (meting, logregel, screenshot, testcommando, exe-/repack-test, self-update-proef of echte klikreeks op de build), plus de regressietoets voor de kern die geraakt kan worden (opstarten, hoofdmenu, host/join, saves, updaten, bestaande tests). "Werkt" of "ziet er goed uit" zonder waarneming is geen toets.
3. **Bewijs** — voer de toets uit op het echte product (niet alleen een unittest of mock), leg de uitkomst vast (voor/na, commando's, logs, screenshots) en beoordeel eerlijk of het spel of de UI er niet slechter van wordt. Mislukt de toets of wordt het drukker, trager of onnodig ingewikkelder: niet shipen — terugdraaien of opnieuw ontwerpen, en eerlijk melden.

**Klaar = doel vastgelegd + toets uitgevoerd + bewijs geleverd.** Zonder die drie is een wijziging niet af, ook niet als hij compileert en de tests groen zijn.

## Prestaties van games

Elke game moet vloeiend draaien, op Windows én op de Mac (`C:\DEV\GamesDev\AGENTS.md` 5.5). Voor TwoFly betekent dat: terwijl een game draait, kost TwoFly geen merkbare fps en veroorzaakt het geen haperingen. Raakt een wijziging wat TwoFly tijdens het spelen doet, of hoe het een game start (ook op de Mac), meet dan de frametijden met en zonder TwoFly.
