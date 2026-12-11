# Disk Contents — images graphiques et documents

Inventaire des formats d’entrée pour les aperçus du fichier sélectionné. Références figées sur A2FileCmd XL 1.0 (`70d60f4`) et Casso Explorer (`c57c591`). Les noms commerciaux sont conservés lorsqu’ils correspondent à une variante ou à une détection particulière. Une ligne indique une capacité de la référence et sert de cible pour POM2.

## Images, animations et ressources graphiques

| Famille | A2FileCmd XL 1.0 | Casso Explorer |
|---|---|---|
| Pages Apple II | Lo-res, double lo-res/DGR, HGR et DHGR bruts, écrans texte 40/80 colonnes, pixmaps et sprites a2dgrx avec masque | Lo-res, HGR et DHGR bruts, variantes DHGR couleur et monochrome dont les noms A2FC/A2FM |
| Pages issues de logiciels de dessin | Dazzle Draw DHGR, KoalaPad/Micro-Illustrator `PICTR.*`, Movie Maker `.BKG` et feuilles de formes `.SHP` | Le lecteur de pages s’applique aux fichiers dont la taille et les métadonnées satisfont sa détection. Exemple publié sur Apple ///, `PIE.PIC` |
| Pages compressées | HGRR et DHRR RLE v1, FOT HGR/DHGR PackBytes, LZ4FH, 816/Paint compacté | FOT HGR/DHGR PackBytes et LZ4FH |
| Graphismes français | Extasie, Arlequin, Purplesoft GRLOAD/GRSAVE | Aucun lecteur dédié trouvé pour ces trois familles |
| Dessins à commandes et formes | Graphics Magician HGR 1982/1984, Graphics Magician DHGR `.DPC`, tables de formes Applesoft | Tables de formes Applesoft |
| Microédition | Print Shop clip art et bordures, The Newsroom photos `PH.*`, bannières `BN.*`. Les panneaux `PN.*` et maquettes `PG.*` donnent accès au texte, aux références et aux emplacements. NRCLIP récupère aussi les pages des collections de clip art sans fichiers individuels | Print Shop clip art Apple II, Print Shop GS monochrome et couleur |
| Polices et icônes | Print Shop et Print Shop Companion, HGR/HRCG dont DOS Tool Kit et Beagle, MGTK, Fontrix | Print Shop et Companion, fontes bitmap HGR Apple II et Apple ///, Fontrix, polices QuickDraw II et icônes Finder IIGS avec masques |
| Films et compositions | Fantavision, Take 1, films Movie Maker, tables Pinball Construction Set `.PB` | Animations Paintworks IIGS et GIF animés |
| MacPaint et images courantes | MacPaint, y compris PNTG en enveloppe MacBinary | MacPaint, GIF87a/GIF89a, PNG, JPEG, BMP |
| Images IIGS | Voir le profil 816/Paint ci-dessus | Super Hi-Res 320/640 brut, SHR PackBytes, Apple Preferred Format (APF), Paintworks, Brooks 3200 couleurs, APP/3201, DreamGrafix, images QuickDraw II brutes et compressées |

Extasie mélange couleur et monochrome dans la même image. Purplesoft associe les plans `.FOTO1` et `.FOTO2` du même dossier. Take 1 utilise les scènes, acteurs, fonds et polices voisins. Le rendu de référence pour Movie Maker est un aperçu couleur 40 × 48. Celui de Pinball Construction Set est une composition statique. Pour Newsroom, la lecture de la structure d’une page et le rendu de la page imprimée ont des critères de validation différents. [Manuel A2FileCmd](https://github.com/habib256/a2filecmd/blob/v1.0/docs/MANUAL.md#pictures-return-or-i) · [Profils complémentaires A2FileCmd](https://github.com/habib256/a2filecmd/blob/v1.0/docs/V1-FORMATS.md) · [Extasie](https://github.com/habib256/a2filecmd/blob/v1.0/src/plugins/extasie.c)

Pour Casso, les familles graphiques viennent du registre des décodeurs. Les contrôles par signature de son lecteur d’images courantes couvrent explicitement quatre familles. [Registre Casso](https://github.com/relmer/Casso/blob/c57c591d719f5d9463a9d48afbbc21b29eeecaca/CassoEmuCore/FileTypes/FileFormatRows.cpp) · [HostImage](https://github.com/relmer/Casso/blob/c57c591d719f5d9463a9d48afbbc21b29eeecaca/CassoEmuCore/FileTypes/HostImage.cpp) · [Super Hi-Res](https://github.com/relmer/Casso/blob/c57c591d719f5d9463a9d48afbbc21b29eeecaca/CassoEmuCore/FileTypes/SuperHiRes.h)

## Texte, traitements de texte et publications

| Famille | A2FileCmd XL 1.0 | Casso Explorer |
|---|---|---|
| Texte simple et enregistrements | Texte Apple DOS/ProDOS, ASCII et high ASCII, texte replié et Markdown dans MDVIEW, texte DOS à enregistrements fixes dans DOSREC | Texte DOS/ProDOS, texte à enregistrements fixes DOS/ProDOS. Son lecteur de texte hôte distingue aussi ASCII, CP437, Windows-1252 et UTF-8 |
| AppleWorks | AppleWorks Classic Word Processor | AppleWorks Classic Word Processor et **AppleWorks GS Word Processor** |
| Documents Apple | Apple Pascal TEXT, Gutenberg/Gutenberg Jr., Magic Window, Teach (fourche de données) | Apple Pascal TEXT, Gutenberg/Gutenberg Jr., Magic Window, Teach avec styles et règles de la fourche de ressources |
| Autres traitements de texte | Apple Writer, MultiScribe TXT/WPF, Épistole, Papyrus/HomeWord, Bank Street Writer, PFS:Write, WordPerfect Apple II, MouseWrite | Aucun lecteur dédié trouvé pour ces familles |
| Publications | The Newsroom `PN.*` et `PG.*`, avec les limites décrites plus haut | Voir les familles AppleWorks et Teach |

Un document Teach dont on a extrait le texte et un document Teach dont on a reproduit la typographie constituent deux niveaux de prise en charge. De même, A2FileCmd montre le contenu des fichiers WordPerfect Apple II, MouseWrite et MultiScribe avec des limites de mise en page. Les lecteurs de référence décrivent aussi le traitement des caractères Gutenberg qui nécessitent une police externe. [Manuel A2FileCmd](https://github.com/habib256/a2filecmd/blob/v1.0/docs/MANUAL.md#read-documents-and-pictures) · [Lecteurs historiques](https://github.com/habib256/a2filecmd/blob/v1.0/docs/LEGACY-READERS.md) · [Traitements de texte](https://github.com/habib256/a2filecmd/blob/v1.0/docs/WORD-PROCESSORS.md) · [Teach dans Casso](https://github.com/relmer/Casso/blob/c57c591d719f5d9463a9d48afbbc21b29eeecaca/CassoEmuCore/FileTypes/TeachDocument.h)

## Sources et données affichables sous forme de texte

| Famille | A2FileCmd XL 1.0 | Casso Explorer |
|---|---|---|
| Programmes BASIC | Applesoft BASIC, Integer BASIC, Apple /// Business BASIC (`.BA3`) | Applesoft BASIC, Integer BASIC, Apple /// Business BASIC, inspection des variables Applesoft |
| Sources assembleur et Logo | Merlin/ED-ASM en high ASCII, S-C Assembler, LISA v2, v3 et LISA 8/16 v4/v5, procédures Apple Logo et Terrapin Logo | Merlin, S-C Assembler, LISA v2 à v5 |
| Tableurs | AppleWorks Spreadsheet, VisiCalc, PFS:Plan, Microsoft Multiplan 1.06 | AppleWorks Spreadsheet et VisiCalc |
| Bases et formulaires | AppleWorks Database, PFS:File, Bank Street Filer AFILER 1.0 | AppleWorks Database |

Les formules et valeurs enregistrées de Multiplan, les cellules recalculées de VisiCalc et les fiches AppleWorks appellent des vues distinctes. Les listings produits par désassemblage, l’inspection de code Pascal/OMF et les cartes ou états de jeux de Casso sont des interprétations de binaires. PNG, RTF et CSV utilisés **en sortie** par un convertisseur ne prouvent pas qu’il sait ouvrir le format correspondant. [Lecteurs A2FileCmd](https://github.com/habib256/a2filecmd/tree/v1.0/src/plugins) · [Registre Casso](https://github.com/relmer/Casso/blob/c57c591d719f5d9463a9d48afbbc21b29eeecaca/CassoEmuCore/FileTypes/FileFormatRows.cpp) · [LISA dans Casso](https://github.com/relmer/Casso/blob/c57c591d719f5d9463a9d48afbbc21b29eeecaca/CassoEmuCore/FileTypes/LisaSource.h)

## Vérification dans POM2

Dans le panneau, sélectionner un fichier lance la détection. Le menu d’interprétation permet également de choisir l’encodage du texte, la longueur des enregistrements ou la largeur d’une feuille de sprites ou de masques. Le curseur **Frame** met la lecture en pause. Quand une image attend une action, **Next picture** avance d’une image. À la fin du nombre de passages prévu, la dernière image reste affichée et **Play** relance la séquence. Les lecteurs à compagnons utilisent les fichiers du même dossier sur le volume monté.

| Grade de preuve | Exemples vérifiés | Ce que le résultat établit |
|---|---|---|
| A · référence indépendante | Première image de Graphics Magician `HOUSE.GMAGIC` et de Fantavision `M.BOUNCE` et `M.CURTAIN` sur le disque XL. La dernière scène utilise un fond compagnon. | Empreinte de tous les pixels égale à celle issue du lecteur de référence A2FileCmd après la même conversion de page HGR en couleurs. |
| B · comparaison ou résultat connu | Les représentations HGR.RLE, LZ4FH et PACKFOT de la même carte, puis DHGR brut et 816/Paint. VisiCalc, Business BASIC Apple ///, PFS, GIF animé, lignes SHR 320/640, remplissage, APF et Paintworks. | Égalité des surfaces, contenu de cellules ou champs attendus, pixels, nombre de trames ou délais selon le test. |
| C · preuve partielle | Movie Maker, formes et polices, Pinball, certaines variantes de documents et d’animations. | Dimensions, présence de glyphes, de texte ou de trames sur les témoins disponibles. La disposition exacte des pages et toutes les variantes de couleur restent à qualifier. |

Les tests se rejouent avec `ctest --test-dir build -R 'disk_(file_preview|preview_formats|preview_media)' --output-on-failure`. Les comparaisons sur le disque XL lisent les fichiers par leur chemin dans le catalogue. Le cas Take 1 vérifie également le diagnostic produit lorsqu’un compagnon manque. [Témoins du disque XL](../../tests/disk_preview_media.cpp) · [Tests de formats et entrées tronquées](../../tests/disk_preview_formats.cpp)

La grille de Disk Contents conserve les coordonnées des feuilles VisiCalc et AppleWorks. Pour `BUDGET.VC`, le test compare le contenu visible des 47 cellules avec celui du lecteur de référence A2FileCmd, après suppression des espaces d’alignement. 46 concordent. En B14, POM2 affiche `1` et A2FileCmd affiche `1.` pour `1/3*3`. La comparaison porte sur les cellules de cette feuille. [Référence VisiCalc A2FileCmd](https://github.com/habib256/a2filecmd/blob/70d60f4449857016d14150433fe7f2e652250b23/tools/visicalc_ref.py)

**Lecture des images.** Dans Disk Contents, *Expand preview* ouvre la vue de lecture. Les flèches gauche et droite parcourent la liste de fichiers affichée ; Échap ramène au catalogue. *Pixel fit* choisit un agrandissement horizontal entier sur les pixels physiques de l’écran lorsque la place le permet. La réduction utilise des niveaux de texture filtrés et le glisser à la souris déplace une image agrandie. Sur les dix fichiers de type `$F2` du volume Extasie `/SLIDE`, les 1 075 200 pixels de Disk Contents concordent avec la décompression de référence A2FileCmd suivie de la règle de rendu mixte AppleWin du test Chat Mauve. Le test du disque XL contrôle également l’empreinte des 560 × 192 pixels de son témoin Extasie. [Comparaison des points Chat Mauve](../../tests/chatmauve_dot_rules_test.cpp) · [Test du disque XL](../../tests/disk_preview_media.cpp)

**Cadence des animations.** Le panneau mesure le temps écoulé sur une horloge monotone. Les retards de rafraîchissement, la pause, les attentes interactives et la fin d’une lecture finie sont testés. Sur la galerie personnelle, les 87 films Fantavision ont aussi été relus et leurs 22 054 intervalles entre présentations comparés à la référence Python A2FileCmd, sans écart à la milliseconde arrondie. Sur le disque XL, les intervalles Fantavision de `M.BOUNCE` (32 images, boucle de 4,676 s) et `M.CURTAIN` (29 images, dernière image atteinte à 19,946 s) sont comparés individuellement au modèle 1,023 MHz d’A2FileCmd. Sur `MV.DEMO`, le lecteur Take 1 rend les 20 présentations de page et les 258 étapes de fondu de la référence. Cette comparaison compte les images ; elle ne mesure pas leur durée sur un Apple II physique. Movie Maker utilise le délai du diaporama automatique normal de MVMOVIE dans A2FileCmd. Graphics Magician avance à la demande comme son lecteur de collections. Les GIF suivent leurs délais en centièmes de seconde et leur compteur de répétitions ; Paintworks utilise des tops de 1/60 s. [Référence Fantavision](https://github.com/habib256/a2filecmd/blob/70d60f4449857016d14150433fe7f2e652250b23/tools/fantavision_ref.py) · [Lecteur Take 1](https://github.com/habib256/a2filecmd/blob/70d60f4449857016d14150433fe7f2e652250b23/src/take1/take1.s)

**Périmètre VidHD.** Le panneau partage le rendu des lignes SHR avec la carte VidHD de POM2. Il accepte les pages standard 320/640 et leurs variantes compressées, dont DreamGrafix 256 couleurs. Les modes à 3 200 couleurs, les ressources QuickDraw II et les documents AppleWorks GS sont hors périmètre. [Manuel VidHD 1.2](https://www.callapple.org/docs/vidhd/VidHD_Manual_1.2.pdf)

**Limites de restitution.** Teach utilise la fourche de données. Les panneaux et maquettes Newsroom exposent le contenu enregistré et les références. La reconstruction des pages imprimées, les variantes rares de couleur de Purplesoft et la fidélité typographique des traitements de texte restent à vérifier. Les photos Newsroom présentes sous forme de fichiers sont couvertes. La récupération de clips sur un support Newsroom brut sans catalogue relève d’un autre outil.

Une image disque trouvée dans le catalogue s’extrait comme tout autre fichier. On ouvre ensuite la copie directement dans POM2. La navigation entre dossiers du volume courant reste disponible.
