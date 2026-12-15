# WOZ boot observations · 2026-12-15

200 titles, one machine profile per disk. Each emulator boots a private read-only copy.
The main score is the fraction displaying a screen at the final checkpoint. A screen can be a menu, prompt or loader. This check cannot prove that a program is playable.

| Profile at 120 s | POM2 | AppleWin | MAME |
|---|---:|---:|---:|
| II+ | 50/50 (100.0%) | 49/50 (98.0%) | 50/50 (100.0%) |
| IIe | 50/50 (100.0%) | 49/50 (98.0%) | 49/50 (98.0%) |
| IIc | 50/50 (100.0%) | — | 50/50 (100.0%) |
| PAL | 49/50 (98.0%) | 49/50 (98.0%) | 49/50 (98.0%) |
| All supported | 199/200 (99.5%) | 147/150 (98.0%) | 198/200 (99.0%) |

## Common titles across all three emulators

| Nominal seconds | POM2 | AppleWin | MAME |
|---:|---:|---:|---:|
| 30 | 145/150 (96.7%) | 142/150 (94.7%) | 144/150 (96.0%) |
| 60 | 149/150 (99.3%) | 147/150 (98.0%) | 149/150 (99.3%) |
| 120 | 149/150 (99.3%) | 147/150 (98.0%) | 148/150 (98.7%) |

## What the captures show

[Reproduce the survey or check a later POM2 build](../../tests/corpus/README.md#three-emulator-woz-matrix).
The local corpus contained 2,834 manifest entries. The reference emulators were
MAME 0.288 and AppleWin libretro (audetto, commit `6e6df2cb`). The gallery
uses 550 boots and 1,650 images. The POM2 column comes from a second full
run after rebuilding the core. All 600 POM2 pixel hashes matched the initial observations after rechecking the first two disks, whose runs overlapped the rebuild.

- **Lemmings** showed the playfield in POM2 and MAME on II+. AppleWin
  showed black at all three checkpoints.
- **Apple World** showed the Anti-M prompt for the original disk in POM2
  and MAME. AppleWin stayed black. The two visible prompts count as screens.
  Neither confirms the application started.
- **Where in the World is Carmen Sandiego** showed the title in MAME at
  60 seconds and a black frame at 120 seconds. That frame alone cannot
  establish a failed boot.
- **Nibbles Away ][ Auto-Load Files v1.2** stayed at the Apple banner in
  all three PAL runs. The [earlier audit](woz-a-day-2026-11-24.md) identifies Nibbles Away ][ as a prerequisite.
  The disk remains in all three denominators.
- **The Games: Summer Edition** was black at 30 seconds in POM2 and MAME,
  then visible at both later checkpoints. **Tip 'N Flip** displayed
  “PLEASE WAIT” on all three emulators throughout. No keys or disk swaps
  were scripted. There was no POM2-only missing screen at 120 seconds.

## Method and limits

Disks come from the local woz-a-day manifest. The sample takes the first distinct eligible SHA-256 values for each machine, in II+, IIc, enhanced IIe, PAL order. The 13-sector, 3.5-inch and IIgs-only cases are excluded. PAL uses the enhanced IIe sample criteria and 50 Hz timing. It does not imply the disk requires PAL.

AppleWin has no IIc profile in this build. MAME uses apple2p, apple2c, apple2ee and apple2eefr. The IIc driver has a fixed Disk II controller and Mockingboard. The French keyboard ROM is marked BAD_DUMP. AppleWin's frontend reports 60 FPS even with its PAL guest clock. The checkpoints are nominal and pictures may differ in timing and palette.

The classifier checks the text page for errors and monitor registers on monochrome screens, then checks for black or boot-banner-only frames. Review all exceptions against the captures. A missing result makes that score incomplete.

S = screen, B = blank, E = disk or boot error, C = monitor, N = boot banner, — = unsupported, ? = missing. Each triplet reads left to right at 30, 60 and 120 seconds.

## Review at 120 seconds

- Lemmings (II+) — POM2 SSS, AppleWin BBB, MAME SSS
- Apple World (IIe) — POM2 SSS, AppleWin BBB, MAME SSS
- Where in the World is Carmen Sandiego (IIe) — POM2 SSS, AppleWin SSS, MAME SSB
- Nibbles Away ][ Auto-Load Files v1.2 (PAL) — POM2 NNN, AppleWin NNN, MAME NNN

## Observations by title

| Profile | Title | POM2 | AppleWin | MAME | Disk SHA-256 |
|---|---|---|---|---|---|
| II+ | Archon: The Light and The Dark | SSS | SSS | SSS | `01004b69e601900f00172f644cace9f968f76f484ede68bc25ec1cc7e25d6508` |
| II+ | Back in Time: Ed-Venture #1 | SSS | SSS | SSS | `008607e62a3e47b8ea8ead67d9513392f071c0ecfc5b114af65c81b4cbbdfb03` |
| II+ | Ballyhoo r97 | SSS | SSS | SSS | `0517f310345480a20d6e4b6531d4e0e3bcad1114362e6d425ea44c51a0e412d6` |
| II+ | Carriers at War Scenario Disk One: Relief of Wake Island | SSS | SSS | SSS | `05849455bffb807c5951ec1bb7e08ca2432f85a8b513db9d4db112fa02f9a2b6` |
| II+ | Championship Golf | SSS | SSS | SSS | `021d4401ae56e1c06133a1b1b946e3c5cb9317fbfb6b4b75c440e532447d362a` |
| II+ | Copy II Plus v7.4 | SSS | SSS | SSS | `0026acdf59a8f4b3704487926fe4db7d1322bd2f532149d19329a8c48276143c` |
| II+ | Dinosaur&#x27;s Lunch | SSS | SSS | SSS | `050542a3dd7f946e395b056841df48c6a11fbfafa11fb5d80d7fd76b1337e8e8` |
| II+ | Dragonworld | BSS | BSS | BSS | `01e8a3a34b3441e4f26e724b06d24f47dee98e81957ad9ed54f45e15c5bdeb22` |
| II+ | Easy as ABC (Spinnaker) | SSS | SSS | SSS | `0489748406a32eef976a5f0bb44b54a62d3397ef3fc4e556c05a4af7627e0c4c` |
| II+ | Echelon | SSS | SSS | SSS | `011bbe051dd93996cf2ae9d8443c8ef8898173935fa53229738ae0bde00a57c0` |
| II+ | Enchanter r10-830810 | SSS | SSS | SSS | `033f814f8028d3688d98aef06f59b93b17280bec663e615e3f4835536a164c04` |
| II+ | English Achievement III v1.0 | SSS | SSS | SSS | `0495a587e9057690e0efae32328fcf587129436b48f3f84e2aca4ea391a006f7` |
| II+ | English Achievement V v1.0 | SSS | SSS | SSS | `031c64dc396f9f679e54dd538ed6dc5152ecf639191dbab9dbf3a7d67a24e30b` |
| II+ | Epoch | SSS | SSS | SSS | `0391de44924c2440b58ae3129dc2cef116576b35320a4bc37095ee304bbcc665` |
| II+ | Essential Data Duplicator 4 Plus v4.1 | SSS | SSS | SSS | `0628824b993cc27d97cd81ec22b7e2e6dd9727d41cd619645dbc46bb95b66de8` |
| II+ | Flip Out | SSS | SSS | SSS | `054919899a1ab9c79aa9ad9851f676367a6f523700c0da3729805abc6a0220ad` |
| II+ | Garbage Gang | SSS | SSS | SSS | `002379ea8662f2e166a8cb76bf87c9f534c785d9a519f34f4bf1b11ca433d341` |
| II+ | GeoArt | SSS | SSS | SSS | `024b3b4aff350388b1c654c319b25f8ff400dd72574aadd7e3fc4b2805e55ef1` |
| II+ | Gobbler | SSS | SSS | BSS | `016308102f1be91dc590c145ee976c3a626b7ff32b3ca9e2bde6e1d9ecc80177` |
| II+ | Gold Rush 1982 | SSS | SSS | SSS | `01350da76dffa839d1f9d786158941d8d3517b8ec6193c8d3abc28d33038f6db` |
| II+ | Guitar Wizard v11611 | SSS | SSS | SSS | `01ca91ae3498bd28df3bf416bab67ce8d0c8d8c91569b21c3a007b4e830c6c28` |
| II+ | Horizon V | SSS | SSS | SSS | `04120f8f57b1f5b173e519f0ecfcbe0cb302d2ac289737db51e4bb2c11ee48f7` |
| II+ | Iggy&#x27;s Gnees: Discrimination, Attributes &amp; Rules | SSS | SSS | SSS | `062d06dbda9f2a38f9907350e6196e095b31cea7d558c6a2442977b042f87c86` |
| II+ | Kids at Work | BSS | BSS | BSS | `05e11487fec52f562d7a415b54010621ba64406b28628f52bf4a7b2f7cc7e88b` |
| II+ | Laser Bounce | SSS | SSS | SSS | `008bf62e0e215c28952e2899fd4080303957c77ab898a972c907fef359907ef6` |
| II+ | Lemmings | SSS | BBB | SSS | `01ff73964e2ea1104b570402498b8aeb11c07782be0518bfbcee99c343aa3da1` |
| II+ | Math Shop Spotlight: Weights &amp; Measures | SSS | SSS | SSS | `02478b430fda48e7483460060d71a3f0f35b03d0040abe26f0f9781f8c41c146` |
| II+ | Merlin&#x27;s Castle | SSS | SSS | SSS | `024ce80a24608e03de7a8be62bb49b19652218195400311e582d46bb0b4528e2` |
| II+ | Micro-LADS 2: Verb Forms | SSS | SSS | SSS | `04957b2243920dbede1a8e9496068eec2ac9f190333ffc97ce1edeeefc43706d` |
| II+ | Microzine No. 13 | SSS | SSS | SSS | `0292f97c7b14c5ff8cd674c0f344ace38946f2e4db67e76eab87a7e1204e826b` |
| II+ | Modern Biology: Genetics | SSS | SSS | SSS | `056bd66c02812dc77513b0330017a527d3ed90f3e75995d78b6781548ef02bc1` |
| II+ | Mr. Pixel&#x27;s Programming Paint Set | SSS | SSS | SSS | `029d3a6d34c1cd052ba37eb46e790bd3ec5cdcf0d8a327ea64f975ca4f56f46a` |
| II+ | Newbery Winners: Sounder | SSS | SSS | SSS | `05af4dd1237a40f37497b91b7387f9e2ff795d9099e445657df7968c46747bfe` |
| II+ | Number Please: Visual and Sequential Memory Practice | SSS | SSS | SSS | `0192434cfb8a9abe4a8f3e82fb06f81d0a6ffcfbef27103101071f0c1c40f461` |
| II+ | Pixit Shape Library #1 | SSS | SSS | SSS | `02fd3335b27e6056b3272159193f24daf72878aea5e6c0741c0f61e62ccbb140` |
| II+ | Playing with Science: Temperature | SSS | SSS | SSS | `01c7185dcd0d0a7850ebc11c223ba9b062bf1f9124abaeba18336b939dbfcf10` |
| II+ | Reading Explorers Volume 2 | SSS | SSS | SSS | `0115c792e152bd62febfc37ce625773204d8c4e62f199f24b64b0757f0e11a12` |
| II+ | Realm of Impossibility | SSS | SSS | SSS | `050d5abeef9c0371036e68cd211cf27e24250bab8fe266e5b520e26ba5347795` |
| II+ | Rescue on Fractalus | SSS | SSS | SSS | `018d25663e0ae959f65c34e507a2d89f6796db6f9ebdce06aad11a356d8a3b28` |
| II+ | Snooper Troops and the case of The Granite Point Ghost | SSS | SSS | SSS | `01b1de20ab7a8096f37cb29a1ff0e2bee347405c5a787893f718ff51f16e1776` |
| II+ | Spy vs. Spy | SSS | SSS | SSS | `0416cbf13a6e45209aab9b724a9a63bca22a3d350c52ff57c44ff18a7ccd3d33` |
| II+ | Subtraction Puzzles v1.0 | BSS | BSS | BSS | `0306d7d553d7784bdd3b2d7f7376bf90208714d9efe46f324ec47f8e83656b03` |
| II+ | Tapper | SSS | SSS | SSS | `01e9d2b31057a55d588289052ca99281480429118834184958def48a30ee4534` |
| II+ | The Memory Machine | SSS | SSS | SSS | `04836b42f62aef0ed5690900886a7143312e45fe9509c4453655b26f2d724771` |
| II+ | The Print Shop Companion rev. 2 | SSS | SSS | SSS | `039130c99064c2acba995206c4891b7bb78bdc7be6eca5acbab0447fc8e4ee4c` |
| II+ | Theatre Europe | SSS | SSS | SSS | `01084e129725df9633638e355f9201852c84b5e2805b1ccf27cd05f4e54ba9dd` |
| II+ | Tip Disk #1 | SSS | SSS | SSS | `04080bb3268ecf1c326f0ff5f7f468fe5cc5ce5f5b74e2a65f9ca8745c4f6f81` |
| II+ | Troll Math Class Level 4: Advanced Addition and Subtraction | SSS | SSS | SSS | `027a0460ab1a43fe43208139f6e070195dd187e4b0350dbb5781ee57e49d1936` |
| II+ | Ulysses and the Golden Fleece | SSS | SSS | SSS | `039d14ae12b0c9194c56aa6c82435f0de23eb85938fd73888793cbbca918fabf` |
| II+ | Where in North Dakota is Carmen Sandiego? | SSS | SSS | SSS | `059ce10e64962604132d43f8b8fb7618207dd9a28f9a29780412b86f6ce6f762` |
| IIe | A.I. | SSS | SSS | SSS | `0bffc0b3a2a2106d692f9d885d59caf77cee3d4204c53f6a7574e06f0f2aa1bf` |
| IIe | Alien Munchies | SSS | BSS | SSS | `0fe7cbc3ecc9c2ec43fa4f62f9e05e9e7fee88abf296ebf6a6ca4b3dd0d4c215` |
| IIe | Alphabet Fun: Big and Little Letters | SSS | SSS | SSS | `127264c071fee29e0a299bd25c330fcffc6cc9773ec655293630d2733456f61b` |
| IIe | Anchorman | SSS | SSS | SSS | `0cfda280121c2c1e24515aed193b7224ffed3af0795d601293607d9e9175f05b` |
| IIe | Apple World | SSS | BBB | SSS | `0fa60455ae35273b369019d8b9378d14422f765bcbe200c6e1f93e565a32383a` |
| IIe | Arizona Mix v1.0 | SSS | SSS | SSS | `0fbe8d105139d335c52b82317d94e84ee8683eed8ca9c24e6075c2729aed647d` |
| IIe | Below the Root | SSS | SSS | SSS | `1397ef2d4098aeb2c3629f80e4066f6e98b91f878b4a5b62ef0e9f55b52dd741` |
| IIe | Bike Hike | SSS | SSS | SSS | `115ffd7dcc35bf6f868cd56e43c8ce75f68861af6a2cb4476bf18ce9727c0da9` |
| IIe | Borg | SSS | SSS | SSS | `11d07e38ca02eb6d60d6ac59d87179e7fe28c3217118011fd7f7bd33875d78cc` |
| IIe | Centauri Alliance | SSS | SSS | SSS | `13bf1acc8b8fdd7a9930f4c5e3cbf619e7427bf52e789ddec16dcd69cae7afcd` |
| IIe | Colonial Conquest v1.1 | SSS | SSS | SSS | `13ecbc1d0cf975e6642fef0e6d4c7138e581bbd91898c32bddafdefe6c1db1f3` |
| IIe | Copy II Plus v9.0 | SSS | SSS | SSS | `1175e77b14806c40c0de79ae44fac61e1ba822d58a5e9adcffe26d24bb94c386` |
| IIe | Crusade in Europe v321.03 | SSS | SSS | SSS | `1149f126d80fec947e609714872621ddcd623abd18c8b1d4df43c61fe3bbcb2b` |
| IIe | Essex | SSS | SSS | SSS | `12ca29a23bf2e0d63b2e4f608749c4726b4b5826422710ea3cb82c08e78bb04f` |
| IIe | Estimation v1.0 | SSS | SSS | SSS | `136ae4ffd021559be10025d1a4e5e4ca550f41d5e101e7bf700d4833fb0f1ea4` |
| IIe | Fight Night | SSS | SSS | SSS | `0f171c2396b5f59a0dc4ddaa340e0d377d977bd7c49a742befbba14db8ded11b` |
| IIe | GFL Championship Football | SSS | SSS | SSS | `10dc6d68a220b3ab62887d8d6c4eba7c486763a17b75a4f2b781f28065eda261` |
| IIe | Keyboard Extended Jazz Harmonies | SSS | SSS | SSS | `107633fe0c4b69a20b034e9da3715631b5c329f7992285ef1ced82b4e4f0bb43` |
| IIe | Koronis Rift | SSS | SSS | SSS | `133bb87dc81f037af9dd22f7c826d9a2d6e3f51c5cefd72d8c00ba393998d751` |
| IIe | Legacy of the Ancients | SSS | SSS | SSS | `0c1cdbe3b5f9a2105030e80e5ee01877918d9d4bd2f912d1bc33b1ed754e546c` |
| IIe | Mathematics Volume 2: Measurement v1.2 | SSS | SSS | SSS | `139f56cfe64358d6203305d53a9352b85f72f23bdce27bd987c3d1784b7d220e` |
| IIe | MECC Outliner v1.0 | SSS | SSS | SSS | `0c7ee8520a04d08730dc5482f85cbbe789247f3ca3d428877a5e7bd822c3af8b` |
| IIe | Micro-LADS 7: Prepositions II | SSS | SSS | SSS | `0d520fac9ac64c0319fe1e2e8e54fd376e1858c42a9043f4c5e6a2134336ac3c` |
| IIe | Moon Patrol | SSS | SSS | SSS | `13dd66d1fe653bd61038cf60a452d7c946cf05ccc8cf41bb35cfa79608b79bd4` |
| IIe | Muppet Math | SSS | SSS | SSS | `0be48109ef653412548b19a3c8f8daf46df0c976c639789bbea11914d6fa4238` |
| IIe | Mystery Sentences rev. 1 | SSS | SSS | SSS | `102149a4930c73812d39d622bcce216e21fa0bc9458cc7cc1a2c5335d97fc10d` |
| IIe | Perspectives in Music History | SSS | SSS | SSS | `124e8f18a1824c74b3204197abc237acc33d09cbe873ee8a312b5769d1ffcd6b` |
| IIe | Pickleface and Other Stories | SSS | SSS | SSS | `0e3b0dbefae7fff5a392dd9010b1c6841b91ba6be2e7d3869c89e9c99021fb88` |
| IIe | Renegade | SSS | SSS | SSS | `0c92ba3b4bb1b9bb63b6a0f220467a43d51737e062a99de1a0d532c28791cabf` |
| IIe | Show Time v1.1 | SSS | SSS | SSS | `0c699ec7b6d4438bb77c75df6cf9a85ff08273e576ae347ecd7a820b7bf47e92` |
| IIe | Stellar 7 | SSS | SSS | SSS | `1382eb2ced274c99c1fa1451784e1a554e92a1808509e95dd3bf830040eb70a5` |
| IIe | Stickybear Opposites Demo | SSS | SSS | SSS | `128f1453432765bfd4773d87088b03e37515f93bae43977e8643eb85bb7713b6` |
| IIe | Sub Battle Simulator | SSS | SSS | SSS | `12991c9a8929290f78fbe1d9729cb1474ab16c6c62ee57f02a3434a91f8c3d30` |
| IIe | Success with Math: 1-2-3 Digit Multiplication v1.0 | SSS | SSS | SSS | `0c1ee10a2d996c33d5f3ff43edb84a009bfa44b5223d5791a9bc2eb5123ec1d5` |
| IIe | The Addition Facts | SSS | SSS | SSS | `121091876f8c2732f20ae3c70a1afc75bb1d959460b3112c95ec5cc05fab93f0` |
| IIe | The Arcade Machine | SSS | SSS | SSS | `10de7261aa410000c621bdc13835a60de5bb93d3d5b6c5dccd63c7b3deeea0fd` |
| IIe | The Banking Simulation | SSS | SSS | SSS | `0a1fe7de5aa142675c12e19cc6c13b855c3c5aeab9888697615168908e6d0283` |
| IIe | The Chessmaster 2000 | SSS | SSS | SSS | `10a4d5a9d2e8e6a474f44b2da025d8648c2e8cde71f1be9448f669f23bc3a201` |
| IIe | The Games: Summer Edition | BSS | SSS | BSS | `107fdc4bf150ca395993abcdff35107f78dc36cdae6f271a9a824a43a20c0aea` |
| IIe | The Hunt for Red October | SSS | SSS | SSS | `1317ca68ebc017897ec9209155654dbac3b7d00fbf87ef0b0cefb6f85f5f06e2` |
| IIe | The Sands of Egypt | SSS | SSS | SSS | `0face7f6b112fa00541a90f7a71c2065c5bb2fe88279eb5d4a677931a4b6b280` |
| IIe | The Spelling Bee | SSS | SSS | SSS | `0d47f0eec2e0e94e001161b79550b94902668f484962de5692524bf357b7bbd7` |
| IIe | Thunder and Lightning | SSS | SSS | SSS | `0c1782cc39b8d116e714845c6f73d84795d9a16a74c2d818c1b646da784f6ec2` |
| IIe | Tip &#x27;N Flip | SSS | SSS | SSS | `10f0465144ae80ceda6179369984d6bb1fef1f4433037b3fb6df98d8747d7b61` |
| IIe | Track Attack | SSS | SSS | SSS | `0f68cf26ab96726988e75fc5281be0d21a92129e6c5459eb2f57c8facc406936` |
| IIe | Typhoon of Steel | SSS | SSS | SSS | `0d659327abc59427285ff7c863a98164c74bf776f404e74cb441b8fd08272b42` |
| IIe | Typing Tutor III with Letter Invaders | SSS | SSS | SSS | `0cc87ff3bc28daaa3e8607042d526cab46da91b007ee53b211b718aeae59034d` |
| IIe | Uncle Clyde&#x27;s Consonant Slides: Blends and Digraphs | SSS | SSS | SSS | `12cbd768349682bab86f643e3655c2a6bd7362ad77d6c9c448740e64b28a9ca9` |
| IIe | Valentine&#x27;s Day Grump | SSS | SSS | SSS | `11ccebf2378c7dc4810aab1b144c7020433c61a05f13c88d23930d59d9e7c469` |
| IIe | Where in the World is Carmen Sandiego | SSS | SSS | SSB | `0bfde1a57ea1cd95c6be04b96319442d9ed9a3ce15c6f7805393f5ac43f65a7f` |
| IIc | 816/Paint v3.1 | SSS | — | SSS | `06ef7276d07a8378c9e04f046c422732b80a6b7145a241cb4bb4d934a29d1889` |
| IIc | Aural Skills Trainer: Basic Chords | SSS | — | SSS | `06833f45aa1a400b57d618d5560d0a9e849fd939cb91ebaa10836cf4460a915c` |
| IIc | Automotive Technician Mathematics Volume 1: Whole Numbers and Fractions v1.0 | SSS | — | SSS | `0bc174e2ddbf0a37e870c4d1117a5b71538f32515c12ef7b0ff4bac88ea04ec3` |
| IIc | Bandits | SSS | — | SSS | `0a2472f65c73eee0afb9b9ec795892a22b967e545fb21ae34dc7f12faf241687` |
| IIc | Banner Books: Your School Day | SSS | — | SSS | `09d336646e2e6c5beb16e89ff8c6495d21729b23b86b7f8db25a3853db9fe200` |
| IIc | BattleTech: The Crescent Hawk&#x27;s Inception | SSS | — | SSS | `032726bd3cc0538214b4e666440b5bcb7a51d2bcb8fb6154aba3d8bc87e1a7c7` |
| IIc | Beagle Graphics | SSS | — | SSS | `08e85697d9203c70e2dd377d219cad81a188581a1b0d0db11a4a5e4374370ce2` |
| IIc | Bill Budge&#x27;s Space Album | SSS | — | SSS | `0907fb8cf89fcb1d932f1d3e050ae77d23bfc50476d4e5e04598fe828074571b` |
| IIc | Bugbyter (Softsmith) | SSS | — | SSS | `0a1adeb441f3dfca17c7efa10f9efe4eeef4a33acf40b76273319da1058e3f4d` |
| IIc | California Games | SSS | — | SSS | `0433e6ab1cd738107db123f6649c694ba136e6358d8fb892b13517e2398215a7` |
| IIc | Chipwits | SSS | — | SSS | `0977e22cc3f08907f5825d22a335be8d73bf59d05a7348fb3da017e4918e4200` |
| IIc | Conflict in Vietnam | SSS | — | SSS | `08619b7b815de03f21786f42dc372eb263ee0a46a181b1cc4121d97b5caa63f2` |
| IIc | Copy II Plus v2.2 | SSS | — | SSS | `0a0d7ad24da9b53b31b2d460a41fa81363afe73628858811584ff2787e28ae21` |
| IIc | Copy II Plus v5.4 | SSS | — | SSS | `0af87c1f16681e53432481c57861e7a99375886b85e7cf906abf4d00372ff3d7` |
| IIc | Copy II Plus v6.0 beta 1 | SSS | — | SSS | `0846b18403ba44fdbad4a1bb918a04f28e8be60b4dd334cd7d4da3640dd368d6` |
| IIc | Crossfire | SSS | — | SSS | `082fdac8d94159886dce024201d2ac28b698f57c0c8c1504d3e6ebf0c2ff84bb` |
| IIc | Death Sword | SSS | — | SSS | `098af140fe3c32b38385e40c9f0131906e4dd6948e5609d58ce95d2846b4d027` |
| IIc | Dr. Livingstone, I Presume? | SSS | — | SSS | `08da870ea2811a5992708b6ef7c0ad35625dcefeddeb2f779f7e8f44af8cc2b1` |
| IIc | Essential Data Duplicator v3.0-1984-05-25 | SSS | — | SSS | `08274a7b3751ac5f5ed2b654a2c5d3d42e0cb500f2f742b15ed75fb70df24507` |
| IIc | French Achievement III: Grammar | SSS | — | SSS | `091a97bf489ddbc20795f03a84f486c0435462f9d71d649af30363da46cab19b` |
| IIc | Hardball | SSS | — | SSS | `098cf6c9a88dd3e3ff32c3095ff24c1b57edad638653bfcffb1711ad6c13df97` |
| IIc | Indiana Jones in Revenge of the Ancients | SSS | — | SSS | `07c6dde9cca02dc14ad9a2e7a43f8ae60ae4f7df0edea2eb18ca2d403396573e` |
| IIc | J-Bird | SSS | — | SSS | `0a164e0bff1d2f3a03a38ede264aaf7c894f6aea1b35b4f0963c771ae9918a61` |
| IIc | Jeopardy! Sports Edition | SSS | — | SSS | `092b1f54c7609476b10800fa204d56243af28676173c50f123a00498e9313dc1` |
| IIc | Knights of Legend | SSS | — | SSS | `08b15e580412c5da9920c63647054e7172a9c160f7d5ee98663a54d5be803d4a` |
| IIc | Laf Pak | SSS | — | SSS | `07bf4ee551fdf3b6efcf99ff7da20eb87c0ba4fcd442230747658f38a4d3c446` |
| IIc | Lazer Silk (Softsmith) | SSS | — | SSS | `08fe689b08ef4e6b4ee6342a997e80adbfd8b205a0b60dc60ed62782161e6e16` |
| IIc | Mathematics Volume 1: Graphing, Logic, and Equations v3.2 | SSS | — | SSS | `0964a9611cd4f693ed2c2acd4346bc9426a37344e0fc2b00d554f1a3c694870e` |
| IIc | Micro League Baseball Box Score / Stat Compiler Disk | SSS | — | SSS | `067d329b5a0b44b591a8025cf4c1be43f62c7e9ffa7eb468894849384e31f420` |
| IIc | Microzine No. 34 | SSS | — | SSS | `08e0a846fc5fe0095dab20296b87cb23cb08937f64d518483bf3afa7090c5daf` |
| IIc | Music Appreciation | SSS | — | SSS | `0830d8a352376424b98395c14707a5180ce92beff2ce149e38ecd995ea543383` |
| IIc | North Dakota Cities with Population 500 and Above | SSS | — | SSS | `02cf8ae8766a12cab239003f79e4b90e2440af6cbb7a764bbc7d35d7c4651b1d` |
| IIc | Picture a Story | SSS | — | SSS | `0ade4fa95fa4853e632e7b5deb194deac8a0945f78648fe79700bc9127667384` |
| IIc | Pinball Paradise | SSS | — | SSS | `08ee35717b0d2a48dc779717647318e2d2344ae9207ca35bbfb42efb7fb62bc9` |
| IIc | Problems in the Use of Infinitives 1988 | SSS | — | SSS | `07976420d70a8592cb796a0edee0a7f873718465bbf4e6b585e7135858023cf3` |
| IIc | Race Car Keys | SSS | — | SSS | `0737a97d144132ddc60489639122455bb6d657887447caba1e8c65f252a47966` |
| IIc | Sorcellerie I: Le Donjon du Suzerain Heretique | SSS | — | SSS | `09cf6d6067774aa879e155a4705b470e38930035ebc186fdfe1d87e9de3e9add` |
| IIc | Star League Baseball | SSS | — | SSS | `0b65bf70570d198d723ee1ec94c0545b2b5eb91c96a96a92469f76b6ee2e7d50` |
| IIc | Summer Games II | SSS | — | SBS | `0b838ba165fa0b6513d3b96e4436bbc17fa92a6296366ca30fae8b8d1e2a2fb9` |
| IIc | Super Taxman 2 | SSS | — | SSS | `07ac907e21e9bfecdc82662287e65563700a223fdb1bc67296ed8ec9be87b70a` |
| IIc | The Ancient Art of War | SSS | — | SSS | `02c9e5b41e5864b7d9de3728452d896b5b1d36f6b9c20d720255c967863dec22` |
| IIc | The Bank Street Writer III v1.1 | SSS | — | SSS | `0966b56a8fc55f7ea49415cfe24a6995d0b61e68d7d2a1f75b8d303effc79062` |
| IIc | The Bank Street Writer III v1.4 Tutorial | SSS | — | SSS | `0850fb6fea15d0b6a8cef46662edce6fb3cd052492c1d83c98b62b0d0f76338d` |
| IIc | The Living Cell | SSS | — | SSS | `01896316f85a70ba4ee44ca23fcffee9992124c48fc64cf998895ec91de43054` |
| IIc | The New Print Shop | SSS | — | SSS | `0139720161fb869e56199506a32ad1e6a758ee45ee3f54b1dda8739e67b3f299` |
| IIc | The Three Rs of Microcomputing v1.1 | SSS | — | SSS | `083eef60f559c7c5629717a49e8d52dbc77144f0eeb0a0aaac133763a6a400bc` |
| IIc | Transylvania 1984 | SSS | — | SSS | `0015fd3dc62793aaf0698789b49da89d0f000502e5678633f57358d8ef5a7dd3` |
| IIc | Ultimore: Slavelords | SSS | — | SSS | `07c95c7784db8b458dbb3aafa17df5f1a16099e3f5656b47f06856d40597b3db` |
| IIc | Victory Road | SSS | — | SSS | `004562103fb2f2f95a871128ebfee2a1ca5813f1f896ce6cb3c70528e6275662` |
| IIc | Zork III r17-840727-B | SSS | — | SSS | `0868bb0c01dd2a0801eb7d265c6cfc4bb52f92d2a1fbcc518f72b6e0d7affd9e` |
| PAL | Aliencounter &amp; Face Flash rev. 2 | SSS | SSS | SSS | `1a4337f135324d1fb4c7907e061f2edcf5f99552e09c330352ad923b52702490` |
| PAL | Animal Hotel | SSS | SSS | SSS | `1542cf57b54491e16ab0d26fa23a335bfe72f65da3c5958ee466abc00af7a73e` |
| PAL | Aural Skills Trainer: Seventh Chords | SSS | SSS | SSS | `15a153794247e5efb586711aeb72858ac75fd0a277000094d3fe2f2f4d379a90` |
| PAL | BIG &amp; little | SSS | SSS | SSS | `19b3ddad006b78ce2bf291d1feba23a63d64df831a5ade099e341336ad134572` |
| PAL | Birds | SSS | SSS | SSS | `170850e52714478ba527960033c1e412a9be7adcac7a143aec8f6b0cbaf41008` |
| PAL | Chemistry Achievement I: Mathematics of Chemistry v1.0 | SSS | BSS | SSS | `1a30d5b3ef7267246f7a82f0bee59c090767e2b4ddfd0a2827ed133fcaff9676` |
| PAL | Columns //e v2.01 | SSS | SSS | SSS | `159b05715231749ec8f632fcdd92415d748f47578a4a37abecf16be691ed32b0` |
| PAL | Computer Generated Mathematics Materials Volume 1: Problem Solving v1.3 | SSS | SSS | SSS | `1acafd601e9b28c22f93ff6004acae7e45f43b939f0d548209744002a907b8b4` |
| PAL | Congo Bongo | SSS | SSS | SSS | `1a72f5f223cce9da817ed382ee302692716562d0066785506cc935097aa0d079` |
| PAL | Conquering Ratios and Proportions v1.1 | SSS | SSS | SSS | `174e6c280cdb6963503979a6fe89ad513585b5b47951740ac45390360de6afe7` |
| PAL | Copy II Plus v5.1 | SSS | SSS | SSS | `16fbbe7054b0952e85e051a5607efe05102362e46c198484747516d9ff4f52b3` |
| PAL | Copy II Plus v8.2 | SSS | SSS | SSS | `16fb72134af2e1725df8d7b9abe2658325e625e084de4aeaba836da5f26833a1` |
| PAL | Crime and Punishment | SSS | SSS | SSS | `157cebf9af2cc433710a0248ae157a072b7a333ece4efa146bbc7de6c2ce6549` |
| PAL | Dividing Fractions | SSS | SSS | SSS | `194e86efb226e1c6191860812d218c4da63964526c467833cf042db968312794` |
| PAL | Eagles v1.0 | SSS | SSS | SSS | `16322a0258106dd024fc075a3050da6d57af7d4a66381c3f81964945c32689c2` |
| PAL | Europe Ablaze | SSS | SSS | SSS | `1483951bf76b0ba6a0049cb9e64924432a96dbb83342658558d47134e60f8591` |
| PAL | Fact or Opinion v10.15.87 | SSS | SSS | SSS | `1950abec43876239f87316ea4db81e87439e55a6940d2dcacb593eb249b4ab11` |
| PAL | Follow Me | SSS | SSS | SSS | `1ad4cc120bd3992e391b307a296d6fba3f05bb39d6d3f4395f4281e5d369b947` |
| PAL | Grammar: Verbs | SSS | SSS | SSS | `1ac1c930b405b6acb7143f19bc5e9e264114f0db85b162129fbdb7afb53fd75e` |
| PAL | Interpreting Graphs | SSS | SSS | SSS | `17007da751694b8b4bc856237427d6b6a8cfd53f5fa68855d6ccee9a9f2c6774` |
| PAL | Juggles&#x27; Rainbow v1.4 | SSS | SSS | SSS | `17fb556429f4cd370b810f79a86346deebe56d6ec979934864cf5f059f0b8dfe` |
| PAL | Jumblezzz | SSS | SSS | SSS | `19d165623dfc9a83a2c39832a199b4ee66f6201fb999acf959e9a4cdbe7c2000` |
| PAL | Keyboard Blues | SSS | SSS | SSS | `16874949638a322d5769b1a34c840837e60a9e8686dc384f5bbcc09fd8ac0aa1` |
| PAL | Measure Works | SSS | SSS | SSS | `1797c4aa23a0c97a8371ca62c071668b95caa9602eb5c90dc5a7db0cc553eb57` |
| PAL | Micro Mother Goose | SSS | SSS | SSS | `16209ba19e7ccd8aebada336515302b74c7b83d0d4d27f08271fcaf62b7985d3` |
| PAL | Micro-LADS 4: Pronouns | SSS | SSS | SSS | `16072cea4ee0eac5b4f46fcab0f18e7e4e32def747c65178affbfabd5eb05e52` |
| PAL | Microzine No. 37 | SSS | SSS | SSS | `17bcf99930f57e723994d073c4cf030a8ffdd8c96677f172f381945dc26f3e48` |
| PAL | Monkey Business rev. 2 | SSS | SSS | SSS | `1abb5e0404f92ca841ab3c87b109ce3cf6154cb7e080d643e31f3cced64821d8` |
| PAL | Moptown | SSS | SSS | SSS | `17e5c631d9dee8ebfcd40c5ef379380abb699db09cc35eeec73ba116c5e3cc74` |
| PAL | Nibbles Away ][ Auto-Load Files v1.2 | NNN | NNN | NNN | `15401223d025d3b8b90ac831ecbbd20fb5886b9339227e867ecc8f988817974e` |
| PAL | Nibbles Away vB1 | SSS | SSS | SSS | `17fc13394803df5fab4b91cedee13547754cd87e22cdda6618c63a5700b3c3a4` |
| PAL | Odd One Out 1990 | SSS | SSS | SSS | `1480a7f93a592c3ab1ab919331a786ffea2d4b6acfee7fdf3c192803e2954efb` |
| PAL | Paper Graphics 1983.1 | SSS | SSS | SSS | `1893d0b4d2f8987703f9a42f0035d55d694b7a6d1f7d40be4da34752ae3a6cc6` |
| PAL | PHM Pegasus | SSS | SSS | SSS | `1ad62be6321e7bf1d5c24f3139d6d3cb6f792e2383b6267af3c341f1e385226a` |
| PAL | Pixit Shape Library #2 | SSS | SSS | SSS | `158e5e12f6d667edaa8376924fdaee35b9472fdfda03e0ff2248c212d8d04920` |
| PAL | Pursuit of the Graf Spee | SSS | SSS | SSS | `1a1f9bd9e53053be8e4e0ae020616a6fd9e69c714ff364381ee6328ef4c9da21` |
| PAL | Quilting Bee v1.0 | SSS | SSS | SSS | `198fa5614b7129813b10814a3977f2d9a907069baaa67af82d109e8db1e6211f` |
| PAL | Science Toolkit | SSS | SSS | SSS | `15f1b0646e8ad4c770c9dc4e2fc1d0720109ed7f45ced8218c1dd2b52dd1206b` |
| PAL | Starcross r17-821021-A | SSS | SSS | SSS | `18f340a6166cee4db4824ea62e57b3bb422c0c96395d22e946020edb4e319827` |
| PAL | Stickybear Opposites | SSS | SSS | SSS | `14ff2ad9416c1de5fcd8a01bd64afbcc299ba45469c2c0b2b8f9c388a88a7cfc` |
| PAL | Suspended r5-830222 | SSS | SSS | SSS | `1749f881dfb8fabb5d1b732c4ad4ee1e3da0bd49be92664a8650908849dc4250` |
| PAL | The American Challenge: A Sailing Simulation | SSS | SSS | SSS | `19b275fe8d3014ae40337f8711da366fdb02ab0cfcbd349feae9d703ea5ea74f` |
| PAL | The Bank Street Writer Expanded Tutorial | SSS | SSS | SSS | `1a31f5fa2c3264674850a1447519ec3174ef9af66cb4222d0cf235b0562bd8d1` |
| PAL | The Graphics Magician v1.0 | SSS | SSS | SSS | `17553b7aa1cde57ca65c12643a27e0f45d77548c9c1c8c77e770bb2b18726506` |
| PAL | The Hazards of Voltageville | SSS | SSS | SSS | `1a7c09307cf08771bc74af8ca6c386851db9768bf42d78e7976523a08c4448e3` |
| PAL | The Multiplication Facts | SSS | SSS | SSS | `161a4705e94545952b7a5e493c4190ae4ef89484af64dada49f5be1af5636546` |
| PAL | The Print Shop Graphics Library Holiday Edition | SSS | SSS | SSS | `1a813044380a10a96adf0bb3cf0541e30d2549ecdbbdf9135925adb93088de63` |
| PAL | The Time Tunnel: American History Series | SSS | SSS | SSS | `1aa7ac309bff6207b12a335692c977b4bbb55f146f600bd14a27c8e19226ca06` |
| PAL | Trolls and Tribulations | SSS | SSS | SSS | `19c016fb9956a300a5cb60bd5b706499f06a8371989582b5d182d145ad98af81` |
| PAL | Un Día Típico | SSS | SSS | SSS | `152391496225f7cb12c4caeeea6d3b7919e7764effee31a66e222e00e1def6a1` |

## Executable SHA-256

- POM2 `45f74583a1c1360c428499bb6bb68b050ef2fd543c9d3e9447bdd7c213b0edec`
- AppleWin `6236a127c4151aa8d7948fa5df71176ab5a1c4e7a57c9b0e2bccc6132434dbad`
- MAME `4c365a6690a2a510b01e184d9ca40a197c115e139bda8ce522301d3fed8194e0`
