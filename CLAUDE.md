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

- Ontwikkelmap: `OneDrive\gamesdev\twofly` (dit repo, branch `main`, remote `github.com/patatties/twofly`, publiek).
- Leveren: `OneDrive\games\TwoFly.exe` en `W:\games\TwoFly.exe` krijgen altijd de nieuwste productie-release
  (de exe uit de GitHub-release), nooit een dev-build. Dat doet alleen de release-agent: VERSION ophogen, bouwen,
  GitHub-release `vX.Y.Z` met `TwoFly.exe`, kopiëren naar beide mappen, en controleren dat OneDrive het bestand
  echt heeft gesynchroniseerd (het staat dan bij Peter tussen de games). Nooit iets starten of testen vanaf `W:`.
- Versie zichtbaar: onderaan elk scherm staat `twofly vX.Y.Z`.
- Auto-update bij starten: nog te bouwen (zie README, "Not yet in the prototype").
- Status alleen in `Documenten\My Games\TwoFly` (logs, cache, uitgepakte steam_api.dll). Niets in het register,
  niets naast de exe.
- Steam: alles als Spacewar (AppID 480). De lobby-tags van de games staan in `src/games.cpp`.
- Testen op de achtergrond: `TWOFLY_TESTMODE=1` (geen focus), `TWOFLY_TAB=games|join|host`,
  `TWOFLY_SCREENSHOT=<bestand.bmp>` met `TWOFLY_SCREENSHOT_SECONDS=<n>` (slaat het venster op en sluit).
  Start bij een test nooit een game zonder dat de gebruiker erom vraagt.
- De games zelf worden niet aangepast vanuit dit repo: TwoFly start ze met de opdrachtregel die ze al kennen.
- Bouwen: `powershell -ExecutionPolicy Bypass -File tools\build.ps1` (llvm-mingw, 32-bit, statisch).
