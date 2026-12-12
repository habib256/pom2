# Casso et POM2 — preuves de compatibilité du 10 décembre 2026

Campagne complétée le 11 décembre 2026. Les grades du projet qualifient chaque affirmation. A exige une mesure sur matériel, B un document primaire, C du code désassemblé, D un autre émulateur identifié, E une affirmation sans source et F une inconnue explicite. Une exécution locale prouve un résultat dans POM2. Une empreinte identifie les octets comparés. Aucune mesure sur matériel physique dans cette campagne.

| Cas | Observation reproductible | Portée de la preuve |
|---|---|---|
| Troll Sports Math, lecteur interne du //c Plus | Le jeu affiche « Please type your name, then press Return. » à 38 002 137 cycles lors du relevé POM2. Comparaison binaire réussie des 8 192 octets de la page HGR avec des démarrages indépendants dans MAME 0.288 et 0.289. | D pour la référence externe. F pour la suite du jeu et la durée sur un //c Plus physique. |
| Troll Sports Math, //e + Liron en slot 5 | Le jeu fixe l’adresse $0305 avec CONTROL $06, télécharge son programme avec $07, puis le fait exécuter avec $05. Le 65C02 du lecteur exécute les appels ROM $E56A et $E162, puis lit $0A0E pour chercher D5 B5. POM2 atteint l’invite à 28 003 590 cycles hôte et vérifie le même SHA-256 HGR que sur //c Plus. | B pour les opérations de téléchargement et l’IWM du lecteur (notes Apple #4 et #5), C pour les instructions exécutées, D pour la comparaison d’écran. Le transport des paquets et les lectures usuelles de blocs restent ceux de POM2. Le placement de la tête reconstruit après une lecture de bloc et la limite de durée d’un appel restent des approximations (F). |
| Merlin Pro 2.33 / ProDOS | Sur une copie privée, extraire SOURCE/PI.NAMES.S, réimporter comme SOURCE/POM2.S, charger et lister dans Merlin. Redémarrer Merlin, charger de nouveau, sauvegarder sous SOURCE/COPY.S et réextraire. Les 459 octets sont identiques, SHA-256 bbfe3355c75e112e96cfb5ccfbbb219696296ca429ddcee6b9854fb20e25ec52. | Exécution du véritable éditeur, comparaison de fichiers. L’assembleur et l’éditeur de liens restent hors de ce scénario. |
| Print Shop / ImageWriter II | Rejouer les 2 097 octets de Casso dans l’émulation à 160 dpi avec ruban quatre couleurs et points carrés. Sur la feuille courante, 1 973 pixels magenta, 1 458 cyan, 5 714 jaunes, aucun autre pixel encré. Le test compare aussi tous les pixels RGB de la feuille 1 360 × 1 760. | D pour l’origine du flux capturé. Empreinte de régression locale pour le rendu. F pour la position et la couleur physiques. [Feuille rendue par POM2](printshop-color-casso-2026-12-10.png) |
| Apple II 3.5 Disk Controller, 800 Ko GCR | La ROM Apple 341-0438-A s’exécute sur le 65C02 de la carte. Depuis le reset du //e, le test lit « Starting Apple II DeskTop... » en entrelaçant les deux banques de l’écran 80 colonnes. | C pour l’autotest SWIM aux adresses $96E9–$9748, D pour la fenêtre de RAM partagée et l’horloge de carte. La perte d’écriture a été reproduite avec l’horloge de la carte mère puis corrigée avec l’horloge GCR propre au SWIM (15,6672 MHz / 2, MAME 0.288, grade D). La ROM écrit et relit les blocs 42 et 1160. Après retrait de la carte, le test compare les 819 200 octets du fichier aux valeurs attendues et vérifie ainsi tous les blocs voisins. Le démarrage de DeskTop couvre séparément une image protégée. Les fonctions de transfert MFM, les chronogrammes et le débit réel restent ouverts. |
| Apple II SCSI Rev C | La ROM 341-0437-A énumère deux disques de 5 Mio (ID 6 et 5). Son pilote ProDOS lit, écrit et relit le bloc 42 avec deux motifs différents. Le test vérifie la retenue du 6502 et les 512 octets de chaque cible, puis rouvre les deux fichiers après retrait de la carte et vérifie les motifs persistés. La ROM rend une erreur avec retenue sur une écriture protégée et une lecture au-delà du dernier bloc, puis accepte une lecture sur l’autre cible. L’activation de la protection après une écriture acceptée a révélé une seconde perte au retrait de la carte. Le test maintient la protection jusqu’au retrait et vérifie que les données antérieures persistent. Un second essai depuis le reset affiche le catalogue S7,D1:/SPACE.TRIP avec BITSY BYE. | C pour le contrat du pilote Apple, D pour le modèle initial de bus et la carte mémoire. B pour la condition d’activation des sorties du NCR 5380. F pour les temporisations sur le bus physique, les autres types de cibles et le DMA IIgs. |

Un essai applicatif commun aux deux cartes démarre BASIC.SYSTEM sur une copie privée du volume SPACE.TRIP. Quatre POKE suivis de BSAVE créent PROOF. Le test extrait le fichier et vérifie ses quatre octets. Un processus neuf redémarre la machine et utilise BLOAD, PEEK et CHR$ pour afficher SCSI à partir des octets rechargés à une autre adresse. Pour la SuperDrive, le système de fichiers de 280 blocs est conservé sur une image GCR de 800 Kio.

Le test UniDisk indépendant du jeu télécharge une routine qui modifie un compteur en RAM, A, X, Y et la retenue. Il contrôle les valeurs retournées par STATUS, restaure une sauvegarde dans un nouveau processeur, exécute de nouveau la routine et refuse un téléchargement qui déborderait des 2 Kio de RAM. Le test de Troll vérifie aussi la restauration de la carte complète avec son média et le rejet d’un enregistrement tronqué.

## Sources et écart constaté

- Casso, révision c57c591d719f5d9463a9d48afbbc21b29eeecaca. Son test fixe 35B52330 comme empreinte FNV-1a de la page HGR. Sur le WOZ ci-dessous, POM2, MAME 0.288 et MAME 0.289 produisent E2042ED4 et la même page octet pour octet. La seconde exécution reprend la version MAME citée par Casso et son jeu de ROM apple2cp passe la vérification de MAME. Le SHA-1 du WOZ est identique (4313b2cecab98701fac6c6724013fd2cc3908a06). Un relevé à chaque fin d’image sur MAME 0.289 trouve E2042ED4 dès l’image 1 741 et aucune occurrence de 35B52330 sur les 3 600 images relevées. Cause trouvée le 2026-12-12 : la RAM à la mise sous tension, pas le disque ni le lecteur. Le jeu n’écrit jamais 40 des 512 octets de la page que l’écran ne montre pas (huit à partir de $3D78, $3DF8, $3E78, $3EF8 et $3F78). Ils gardent le motif de départ, 00 FF dans MAME et POM2, FF FF 00 00 dans Casso (`CassoEmuCore/Core/DramPowerOnPattern.cpp`, même révision). Démarré avec le motif de Casso, POM2 donne 35B52330, sur //c Plus comme sur //e + Liron : l’image visible est la même dans les trois émulateurs. Les deux empreintes sont fixées par `troll_sports_math`. [Protocole publié par Casso](https://github.com/relmer/Casso/blob/c57c591d719f5d9463a9d48afbbc21b29eeecaca/specs/048-smartport-drives/validation.md#copy-protected-35-inch-woz-t055) [Test Casso, lignes 1189 à 1275](https://github.com/relmer/Casso/blob/c57c591d719f5d9463a9d48afbbc21b29eeecaca/ScenarioTests/Floppy35BootTests.cpp#L1189-L1275)
- B. Apple décrit les paramètres du téléchargement, la RAM du lecteur intelligent et l’IWM à $0A00. [Apple, UniDisk 3.5 Technical Notes #4 et #5](https://mirrors.apple2.org.za/Apple%20II%20Documentation%20Project/Peripherals/Disk%20Drives/Apple%20UniDisk%203.5/Documentation/Apple%20UniDisk%20Technical%20Notes.pdf)
- B. Pour le NCR 5380 en initiateur, I/O et la concordance de phase conditionnent les sorties DB0–DB7. L’absence de cette condition laissait le dernier octet envoyé polluer le statut. Le test échouait avec A=$FF après le transfert de 512 octets. [NCR SP-1051, mars 1986, page imprimée 12](https://ftpmirror.your.org/pub/misc/bitsavers/pdf/ncr/scsi/SP-1051_NCR_5380-53C80_SCSI_Interface_Chip_Design_Manual_Mar86.pdf#page=14)
- D. Les deux contrôleurs de référence dans MAME sont épinglés à mame0288. [Apple 3.5 Disk Controller](https://github.com/mamedev/mame/blob/mame0288/src/devices/bus/a2bus/a2superdrive.cpp) · [Apple SCSI](https://github.com/mamedev/mame/blob/mame0288/src/devices/bus/a2bus/a2scsi.cpp)

## Entrées de l’essai

| Entrée | SHA-256 |
|---|---|
| [Troll Sports Math, 00playable.woz](https://archive.org/download/wozaday_Troll_Sports_Math_800K/00playable.woz) | d8f5e3e7a0ace326689af0afd16503c4327b1f38d3db3d233c4877e1948dfc1f |
| [Merlin Pro 2.33, face A](https://archive.org/download/MerlinProMacroAssembler/Merlin-proProdos2.33-a.dsk) | 90ddc687d78373b034b0576badee5f46ef6c0ad74e232acdf04fd171d418b9dc |
| [Flux Print Shop](https://github.com/relmer/Casso/blob/c57c591d719f5d9463a9d48afbbc21b29eeecaca/specs/015-printer-support/captures/printshop-color-testpage.bin) | 2871a11c8eb12f5b3545807daa84954cde6ebae314131a3033f845efd539b287 |
| ROM UniDisk du lecteur (`roms/unidisk.bin`, 8 Kio) | 9f9f9160938f0b69c6f532f9acf194e3b48de8b195b6b47faad8423d6c1e3cce |
| ROM SuperDrive 341-0438-A | 084587835c1d2c92f5708a9745fdd43ba32136fcdb861a12ee7d690de22dc172 |
| ROM SCSI 341-0437-A | 5e1efe51b2c8be901ab4283c671bd84364a574845b7269f92bdddc4dae9ae5d5 |
| A2DeskTop-1.5-en_800k.2mg | 9b58ce262d3865fb00d390b1a47029e23a7214a151389075b8ec2645b232720b |
| ProDOS_2_4_3.po, volume SPACE.TRIP | 1856e66e42eb4575e069ff6e84b47bd2d6ddffcfb2c9c6324e7afbf471a627d0 |

## Rejouer

Depuis la racine du dépôt avec une compilation native et les médias locaux, définir les chemins puis exécuter les tests. CTest marque une fixture absente comme ignorée. Avec les fixtures utilisées, le résultat attendu est dix réussites.

```sh
export POM2_UNIDISK_ROM=/chemin/unidisk.bin
export POM2_TROLL_WOZ=/chemin/TrollSportsMath.woz
export POM2_MERLIN_PRO_DISK=/chemin/Merlin.dsk
export POM2_PRINTSHOP_CAPTURE=/chemin/printshop-color-testpage.bin
export POM2_SCSI_ROM=/chemin/341-0437-a.bin
cmake --build build --target pom2_headless pom2_prodos test_troll_sports_math test_printshop_capture test_unidisk_control test_superdrive_gcr_write test_superdrive_gcr_firmware test_apple_scsi_firmware
ctest --test-dir build -V -R 'troll_sports_math|merlin_prodos_roundtrip|printshop_capture|superdrive_gcr|apple_scsi_firmware|scsi_prodos_roundtrip|superdrive_prodos_roundtrip|unidisk_control'
POM2_TRACE_SMARTPORT_BUS=1 build/tests/test_troll_sports_math liron
POM2_MEDIA_WRITE_DEFAULT=protected build/pom2_headless --iie --superdrive-800 disks_3.5/A2DeskTop-1.5-en_800k.2mg --cycles 20000000 --screenshot /tmp/desktop.png
POM2_MEDIA_WRITE_DEFAULT=protected build/pom2_headless --iie --scsi-hd disks_5.4/dsk/ProDOS_2_4_3.po --cycles 20000000 --screen-text
```

Pour la mesure indépendante, utiliser MAME 0.288 ou 0.289 et des ROM vérifiées par `mame apple2cp -verifyroms`. Démarrer avec `mame apple2cp -flop3 TrollSportsMath.woz -autoboot_script dump.lua -nothrottle`. Le script ci-dessous écrit la page au bout de 3 600 images. Le résultat comparé avec `cmp` a pour SHA-256 fe7faee0bf18d96bd121cd40fb916adcff4dd23d86989e6b9663b1bab47e0445.

```lua
local frames = 0
emu.register_frame_done(function()
    frames = frames + 1
    if frames == 3600 then
        local bus = manager.machine.devices[":maincpu"].spaces["program"]
        local out = assert(io.open("mame-main.hgr", "wb"))
        for address = 0x2000, 0x3fff do
            out:write(string.char(bus:read_u8(address)))
        end
        out:close()
        manager.machine:exit()
    end
end, "frame")
```

## Vérifications du 11 décembre 2026

| Périphérique | Opération exécutée et résultat vérifié | Portée de la preuve |
|---|---|---|
| Disk II | DOS 3.3 démarre depuis une WOZ 2.1 constituée de pistes FLUX synthétiques. BLOAD retrouve les 777 octets insérés avant l’encodage. BSAVE crée un second fichier. Après éjection et nouveau démarrage, BLOAD relit les 777 octets à une autre adresse. Applesoft sauvegarde aussi son propre programme et le réexécute après redémarrage. Le résultat de 123 × 456 est 56 088. Le test vérifie aussi le CRC de l’image. | C pour l’exécution du logiciel Apple. La variation de durée est synthétique. F pour la correspondance avec une disquette physique. |
| Liron | Les handlers de la ROM UniDisk reçoivent le paquet de données de CONTROL 5, 6 et 7 via l’IWM, décodent les octets et acquittent la réception. Une routine téléchargée lit LAST sur deux lecteurs. Le test vérifie aussi l’écriture persistante sur le second lecteur. Troll atteint l’invite de saisie. | C pour les instructions exécutées, D pour l’écran comparé avec MAME. Les commandes ordinaires de blocs utilisent toujours le répondeur SmartPort. |
| Uthernet II | WGET65 télécharge un fichier de 2 201 octets fourni sur la boucle locale. Après éjection, l’outil ProDOS le compare intégralement. Contiki démarre WEBSERV.SYSTEM avec une configuration IP statique et sert son propre INDEX.HTM via une redirection de port. Le client vérifie le statut HTTP et tout le corps. Ce cas a révélé un défaut de découverte ARP lorsque le client hôte se connecte en premier. | Exécution des deux logiciels et comparaison des octets aux deux extrémités. F pour le comportement électrique de la carte. |
| Super Serial Card | La ROM Apple configure le 6551 depuis BASIC (300 bauds, 7 bits, parité paire). Après PR#2 puis IN#2, BASIC exécute la commande revenue par la boucle série et affiche 42. Kermit 3.87 démarre avec son pilote SSC et répond à PWD. | C pour la ROM. La boucle est logicielle. Le test Kermit couvre le démarrage et la commande locale. |
| SCSI | Après un reset, le 6502 passe par la ROM Rev C en slot 7, puis par le slot 6 et atteint la bannière DOS 3.3. Deux configurations sont vérifiées séparément, sans cible et avec une cible dont le bloc zéro est inamorçable. | C pour le parcours des ROM Apple. F pour les délais du bus réel. |
| SuperDrive | La ROM Apple écrit et relit onze blocs répartis sur les cinq zones GCR d’une image 800 Ko, dont le dernier bloc. Après éjection, comparaison intégrale des 819 200 octets. | C pour les transferts de la ROM. F pour le débit physique et le mode MFM. |
| Print Shop | Le programme Color Print Shop exécute son impression de test en quatre couleurs via la ROM Apple II Parallel. Ses 2 097 octets correspondent exactement à la capture de Casso. Le rendu de ces octets est comparé sur les 1 360 × 1 760 pixels RGB, SHA-256 74e4df1eb653d54d8096f41ce232515e813769420b64f21ee9a180e917e80524. | D pour la comparaison avec le flux de Casso. La feuille est une référence de régression POM2. F pour la comparaison avec une impression papier. |

Les cinq tests supplémentaires utilisent des copies temporaires. Fournir les chemins POM2_PRINTSHOP_DISK (ColorPrintShop.DSK), POM2_IP65_DISK, POM2_CONTIKI_DISK et POM2_KERMIT_DISK. Les empreintes des éditions testées sont dans tests/card_scenarios.py. Lancer la commande suivante en complément des tests ci-dessus.

```sh
cmake --build build --target card_scenario_machine pom2_dos33 test_ssc_firmware test_smartport_liron_parity
ctest --test-dir build --output-on-failure -R 'guest_(flux|printshop|contiki|wget|kermit)|ssc_firmware|smartport_liron_parity'
```

## Ce que je reprendrais ensuite hors des cartes

1. **L’édition d’un disque monté depuis un outil hôte.** Casso reconstruit un programme hors de l’émulateur, puis le fait charger par l’Apple déjà en marche. L’essai « Disque DOS 3.3 modifié pendant l’exécution » ci-dessous complète désormais le redémarrage à froid de l’essai WOZ. [Scénario de disque partagé](https://github.com/relmer/Casso/blob/c57c591d719f5d9463a9d48afbbc21b29eeecaca/ScenarioTests/GuestVisibleSharedImageTests.cpp)
2. **La vérification d’une sauvegarde interrompue.** Les essais de Casso comparent toute l’image avant et après un échec et font lire le fichier pendant son remplacement. Reprendre cette méthode permettrait de vérifier que le lecteur concurrent voit une version complète du volume, y compris si un fichier temporaire subsiste après l’arrêt du processus. [Scénarios de validation d’une écriture](https://github.com/relmer/Casso/blob/c57c591d719f5d9463a9d48afbbc21b29eeecaca/ScenarioTests/DiskFileCommitScenarioTests.cpp)
3. **Les références produites par le logiciel Apple pour les outils de développement.** Casso compare une fixture tokenisée à ce qu’Applesoft stocke lui-même. Pour POM2, la méthode peut s’appliquer aux listings BASIC, puis aux objets produits par Merlin sur disque. Le test Merlin de cette campagne couvre le source enregistré. La comparaison de l’objet assemblé constitue une expérience distincte. [Corpus Applesoft](https://github.com/relmer/Casso/blob/c57c591d719f5d9463a9d48afbbc21b29eeecaca/ScenarioTests/BasicCorpusFixtureTests.cpp) · [Spécification des sorties assembleur sur disque](https://github.com/relmer/Casso/blob/c57c591d719f5d9463a9d48afbbc21b29eeecaca/specs/026-assembler-to-disk/spec.md)

## Disque DOS 3.3 modifié pendant l’exécution

Sur un //e avec Disk II en slot 6, le système hôte remplace atomiquement une image DOS 3.3 montée par une autre image de même taille. Chaque version contient le fichier binaire BUILD de 777 octets. L’essai utilise deux vrais fichiers hôtes et un seul processus Apple II.

| Moment | Observation dans le DOS invité |
|---|---|
| Avant remplacement | BLOAD à $2000 charge la première version. CALL écrit $21 à $6000. |
| Après remplacement du fichier hôte | BLOAD à $3000 retrouve intégralement la première version, même après l’arrêt du moteur. |
| Après **Reload from file** dans le panneau Disk II, moteur arrêté | BLOAD à $4000 retrouve intégralement la seconde version. CALL écrit $5C à $6000. Un témoin indépendant en RAM à $61A8 conserve sa valeur. |
| Après BSAVE de GUESTCOPY sur ce même disque | La relecture est refusée tant que les écritures invitées sont en attente. Après éjection, l’outil DOS hôte extrait BUILD et GUESTCOPY du fichier remplacé et vérifie les 777 octets de chacun. |

La commande s’applique aux images sectorielles brutes de 140 Kio. Elle prépare les pistes hors du verrou CPU, puis vérifie à nouveau le lecteur avant de les remplacer. Elle conserve la position de tête et la session CPU. Une demande pendant la rotation est refusée et peut être renouvelée après l’arrêt. L’essai suppose que l’éditeur hôte publie une image complète par remplacement atomique.

**Preuve.** Le résultat décrit une politique de partage de fichier hôte mesurée dans POM2. Casso fournit le scénario de comparaison (**D**) et simule le changement par un lecteur d’image et une horloge injectés. La notion de relecture d’un fichier hôte n’a pas d’équivalent matériel à grader A. [Scénario Casso, révision c57c591](https://github.com/relmer/Casso/blob/c57c591d719f5d9463a9d48afbbc21b29eeecaca/ScenarioTests/GuestVisibleSharedImageTests.cpp)

Pour reproduire avec le disque maître DOS 3.3 et les ROM locales, construire card_scenario_machine et pom2_dos33 puis lancer `ctest --test-dir build -V -R '^guest_shared_disk$'`.
