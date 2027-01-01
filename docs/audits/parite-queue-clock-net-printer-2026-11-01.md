# Audit de parité — reliquats horloge, réseau, imprimante, série (2026-11-01)

Tranche « 22+ » du brief `docs/audits/BRIEF-parite-amont.md` : les citations que
les tranches précédentes n'ont pas touchées pour dix fichiers amont, dans quatre
dépôts. Liste obtenue par :

```
grep -rnoE '[A-Za-z0-9_]+\.(cpp|h|lst):[0-9]+(-[0-9]+)?' src/ \
  --include='*.cpp' --include='*.h' \
 | grep -E ':(a2thunderclock\.cpp|upd1990a\.h|uthernet\.cpp|printer\.cpp|ctronics\.cpp|imagewriter\.h|iw_charmaps\.h|W5100\.h|IPRaw\.cpp|SerialComms\.cpp):'
```

**24 citations** : `a2thunderclock.cpp` 6, `upd1990a.h` 1, `uthernet.cpp` 3,
`printer.cpp` 2, `ctronics.cpp` 1, `imagewriter.h` 3, `iw_charmaps.h` 3,
`W5100.h` 2, `IPRaw.cpp` 2, `SerialComms.cpp` 1.

**État** : les citations ont été corrigées et ré-épinglées dans le code, qui
fait foi. Le constat 1 est corrigé ; du constat 2, seul le point D0-D4 reste
ouvert. Verdicts, par site de citation : 16 OK, 3 OK sur une révision ancienne,
5 DÉCALÉE ; aucune ABSENTE, INEXACTE ni NON-PINNÉE. Tableaux de verdicts et de
datation : historique git de ce fichier.

**Révisions lues** (celles des constats et des pistes ci-dessous ; le code en
cite de plus récentes) : MAME `mame0287` ; FujiNet `f0ac9dd959` ; greg-kennedy
`68ea1d08e6` (= GSport `199e2f9a76` pour `imagewriter.h`, `abae7bcdfd` pour
`iw_charmaps.h`) ; AppleWin `W5100.h` `b3e617f1e5`, `IPRaw.cpp` `cb1366f485`,
`SerialComms.cpp` `56c95d3126`.

**Le `printer.cpp` n'est pas MAME.** Les deux citations
(`FujiNetLink.h`, `FujiNetCard.h`) écrivent le chemin en entier :
`lib/device/iwm/printer.cpp:32`, c'est-à-dire le firmware FujiNet
(`FujiNetWIFI/fujinet-firmware`). MAME n'a pas de `printer.cpp` pertinent ici.

**Arbitres trouvés au-dessus des émulateurs.**

- **ThunderClock Plus** : le schéma relevé sur une carte réelle par Mark Aikens
  (`markadev/AppleII-RevEng`, `Thunderware-Thunderclock-Plus/Schematic.pdf`,
  rév. 880-02, daté 2024-11-03), avec le dump U9 v1.3 du même dépôt. C'est une
  lecture du silicium par un tiers, pas une mesure (grade proposé « A- », à
  abaisser en B si le dépôt réserve A aux mesures) : je l'ai lue au niveau des
  portes (U3 74LS174, U6 74LS74, U7 74LS109, U8 74LS126, U10 74LS27). Y1 est un
  quartz de 32,768 kHz sur XTAL/XTAL' de U1, et U1 un PD1990AC à C0-C2
  parallèles. Le manuel ThunderClock, introuvable pendant cette tranche, est
  cité depuis dans `ClockCard.cpp`.
- **ImageWriter II** : *ImageWriter II Technical Reference Manual* (Apple 1985),
  le PDF que la tranche 8 a récupéré (archive.org renvoie aujourd'hui une
  erreur 500 ; lu sur une copie locale temporaire, non conservée).
  Table 2-1 p. 22 et Figure 2-2 p. 24 (PDF pp. 46 et 48), lues sur l'image de la
  page et non sur l'OCR, qui est illisible pour cette figure.
- **6551** : les lignes de grade B de `docs/archive/parite-mos6551-2026-11-01.md` (R6551,
  bits d'état 5-6).
- **W5100 / Uthernet II** : les sources de `docs/archive/parite-uthernet2-2026-11-01.md`.
- **IPv4** : RFC 791 (IHL minimal = 5).

---

## Constats

Deux constats sur la ThunderClock Plus, tirés du schéma relevé. MAME a les
mêmes écarts (il ne modélise même pas l'interruption) : ce ne sont pas des
AMONT FAUX.

### 1. L'interruption s'acquitte par une lecture avec A3 = 1 — corrigé

`ClockCard::deviceSelectRead` / `deviceSelectWrite` suivent le schéma ; le
listing C-2 du manuel donne les deux lectures dans le même ordre. Règle et
sources : docs/dev/card-thunderclock.md § ThunderClock Plus (ProDOS clock card). Épinglé par `clock_card_smoke`.

Les portes, lues sur le schéma rév. 880-02 :

- STATUS_RD = NOR(Q3, /DEVSEL, CTRL_WR), toute lecture de `$C0nX`, horloge U7B
  (74LS109) avec J = K' = A3 : U7B mémorise A3 de la dernière lecture ;
- son /Q tient U6B (74LS74, requête, horlogée par le front montant de TP,
  D = autorisation U6A) en reset, et force à 0 le drapeau U7A (J = U6B.Q,
  K' = U7B./Q, horloge Φ0), qui attaque D5 en lecture et Q1 → /IRQ ;
- une écriture ne touche ni U7B ni U7A ; /RES positionne U7B (S) : après RESET,
  aucune requête ne naît avant une lecture à `$C0n0-$C0n7`.

Le firmware U9 v1.3 n'accède qu'à `$C080,Y` (12 accès, tous en STA/LDA abs,Y à
l'offset 0).

### 2. Le port `$C0nX` n'est pas décodé — corrigé, sauf D0-D4

Corrigé : une écriture à n'importe quel `$C0nX` charge le latch, et une lecture
rend TP sur D6. Au schéma, CTRL_WR = NOR(Q3, /DEVSEL, R/W') ne reçoit aucune
ligne d'adresse ; elle horloge U3 (74LS174 : D0 DATA_IN, D1 CLK, D2 STB, D3 C0,
D4 C1, D5 C2) et U6A (D6 = autorisation IRQ).

**Ouvert.** En lecture, U8 (74LS126) ne pilote que D7 = DATA_OUT, D6 = TP (U1
broche 10, tirée par R5) et D5 = drapeau IRQ : D0-D4 restent en l'air (bus
flottant). `ClockCard::deviceSelectRead` les rend à 0. Gravité MINEUR, confiance
PLAUSIBLE ; aucun logiciel connu n'en dépend. Ce qui trancherait : lire D0-D4 à
`$C0n0` sur une carte réelle.

### AMONT FAUX — POM2 a raison contre l'amont

```
### AMONT FAUX 1. Le DIB de l'imprimante FujiNet se déclare MODEM
Fichier      : src/FujiNetLink.h (isPrinter), src/FujiNetCard.h
Amont        : FujiNet lib/device/iwm/printer.cpp:41 @ f0ac9dd959
Gravité      : —
Confiance    : CONFIRMÉ (lu sur les 35 révisions)
Divergence   : `dib.type = SP_TYPE_BYTE_FUJINET_MODEM` (0x15). Avant
               6b28e707d3 (2026-06-27, « simplify DIB packet creation »), le
               même fichier envoyait SP_TYPE_BYTE_FUJINET_PRINTER (0x14) : c'est
               une régression de ce commit, toujours sur HEAD. POM2 reconnaît
               l'imprimante à son nom « PRINTER » ou au type 0x14, donc marche
               avec les deux époques du firmware.
Protège      : un « alignement » qui reconnaîtrait l'imprimante par son seul
               type perdrait l'imprimante de tout FujiNet postérieur au
               2026-06-27.

### AMONT FAUX 2. MAME ne câble pas TP sur /IRQ
Fichier      : src/ClockCard.cpp (advanceCycles)
Amont        : MAME a2thunderclock.cpp @ mame0287 (aucun tp_callback)
Gravité      : —
Confiance    : CONFIRMÉ côté MAME (lu) ; côté carte, schéma : U1.TP → horloge
               U6B → U7A → Q1 → /IRQ.
Divergence   : POM2 modélise l'interruption périodique (déjà dit « POM2-original »
               par DEV § ProDOS clock card). Le schéma lui donne raison sur le
               principe — voir le constat 1 pour l'acquittement.

### AMONT FAUX 3. getIPPayload accepte un IHL < 5
Fichier      : src/W5100Device.cpp (getIpPayload)
Amont        : AppleWin IPRaw.cpp:144-150 @ cb1366f485
Gravité      : —
Confiance    : CONFIRMÉ (lu ; RFC 791 §3.1 : « the minimum value for a correct
               header is 5 »)
Divergence   : AppleWin calcule `payload = frame + 14 + ihl*4` sans borne
               basse : une trame IPv4 avec IHL = 1 livre au socket IPRAW une
               « charge utile » qui commence dans l'en-tête IP. POM2 rejette la
               trame (`ipv4HeaderSize < sizeof(Ip4Header)`).
```

---

## Pistes examinées et écartées

- **Brochage du latch ThunderClock** (bit 0 DATA_IN … bit 5 C2) : identique
  dans MAME, POM2 et le schéma (U3 : D0→DATA_IN, D1→CLK, D2→STB, D3→C0, D4→C1,
  D5→C2).
- **Reset du latch** : `/RES` attaque `/Mr` de U3, qui remet STB/CLK/C à 0 sans
  front STB ; POM2 remet `prevWrite = 0`, même effet.
  `/RES` remet aussi U6A (autorisation) et U7A (drapeau) à 0, comme `onReset`.
- **Requête sur front montant de TP, gardée par l'autorisation** : U6B horlogé
  par TP, D = U6A.Q ; POM2 pareil.
- **Fenêtre `$C800` conditionnée à l'EPROM 2 Ko** : VOULUE, documentée à
  `ClockCard::takesC800`. Avec l'EPROM, même résultat que MAME.
- **`CnXX` = première page de l'EPROM** : le schéma alimente A8-A10 de U9 par
  U4A/U4B (A8·A9 / A9·A11), cohérent avec MAME (`read_cnxx` = `m_rom[offset]`) ;
  pas d'écart observable trouvé.
- **Code de mode 7 = TEST** : relevé de `upd1990a.cpp`, déjà tranché par la
  tranche 15 ; non rouvert.
- **Table des jeux nationaux ImageWriter** : justes contre la Figure 2-2 du TR
  pour les huit langues. La figure montre douze colonnes, mais `$24` (`$`) et
  `$5E` (`^`) sont les mêmes dans toutes les langues : la table amont à dix
  points est complète.
- **`bitGraphicParams.remBytes` élargi à 32 bits** : sans effet (ESC G prend au
  plus 4 chiffres).
- **« Wide fanfold (14 x 11 in) » = 1071 pt** : 1071 pt = 14,875 po, le format
  standard 14⅞ × 11 ; seule l'étiquette (amont et POM2) arrondit. Pas de
  comportement.
- **Pull-ups d'un port Centronics vide** (`GrapplerCard::lineBits`) : la
  citation est juste ; la polarité des bits de la Grappler+ relève de
  `docs/archive/parite-grappler-2026-11-01.md`, non rouverte.
- **Masque A0/A1 de l'Uthernet II** : juste, déjà B dans la tranche 7.
- **`createEth2Frame`** : en-tête identique à AppleWin (version 4, IHL 5, id 0,
  fragment 0, somme RFC 1071, octet impair compté comme octet bas sur hôte
  petit-boutiste = bon résultat). La W5100 v1.1.6 n'a pas de registre de
  fragmentation (« Not support IP Fragmentation ») : pas de DF à poser.
- **DCD/DSR actifs bas sur la SSC** : juste ; le sujet a été traité par les
  tranches 5 et 14, non rouvert.
- **IA conservée au reset du CS8900A** : VOULUE (tranche 4).

---

## Ce qui n'a pas été vérifié

- **Le schéma est un relevé de tiers**, d'une seule carte et d'une seule
  révision, lu sur l'image du PDF (les liaisons U10A/U10B, U7B J/K', l'entrée
  D6 = TP de U8A), pas dans le netlist KiCad (`.kicad_sch`). Ce qui trancherait
  le constat 1 : sur une carte réelle, lire `$C0n0` deux fois après un front TP
  et regarder D5, puis lire `$C0n8`.
- **Uthernet I et Ctrl-Reset** : que la carte relie RESET du bus au CS8900A
  reste un [F] (MAME ne le fait que depuis `f135a4e417`, 2025-11-10) ; sources et
  mesure qui trancherait dans `UthernetCard.cpp`.
