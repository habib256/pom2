// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core_options.hpp"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

namespace pom2::libretro {
namespace {

struct Choice {
    const char* value;
    const char* en;
    const char* fr;
};

struct Category {
    const char* key;
    const char* en;
    const char* fr;
    const char* infoEn;
    const char* infoFr;
};

struct Option {
    const char* key;
    const char* category;
    const char* en;
    const char* fr;
    const char* infoEn;
    const char* infoFr;
    std::vector<Choice> choices;   // the first one is the default
};

const Category kCategories[] = {
    {"system", "System", "Système",
     "Machine, processor and video standard. Changes apply when the content is reloaded.",
     "Machine, processeur et standard vidéo. Les changements s'appliquent au rechargement du contenu."},
    {"video", "Video", "Vidéo",
     "Monitor and RGB card.", "Moniteur et carte RVB."},
    {"audio", "Audio", "Audio",
     "Speaker and Mockingboard.", "Haut-parleur et Mockingboard."},
    {"input", "Input", "Entrées",
     "Joystick, paddles, keyboard and mouse.", "Joystick, paddles, clavier et souris."},
    {"media", "Disks", "Disques",
     "Disk drives, write protection and saving.", "Lecteurs, protection en écriture et sauvegarde."},
};

std::vector<Choice> percent(int from, int to, int step, int first)
{
    static std::deque<std::string> storage;   // never moves its strings: stable c_str()
    std::vector<Choice> out;
    const auto add = [&](int value) {
        storage.push_back(std::to_string(value) + "%");
        out.push_back({storage.back().c_str(), nullptr, nullptr});
    };
    add(first);
    for (int value = from; value <= to; value += step)
        if (value != first) add(value);
    return out;
}

const std::vector<Option>& options()
{
    static const std::vector<Option> table = {
        // ---- System ----------------------------------------------------
        {"pom2_machine", "system", "Machine (restart)", "Machine (redémarrage)",
         "Automatic picks the machine a WOZ disk names, then the first one whose firmware is in "
         "system/pom2: //e Enhanced, //e, //c, ][+, //c Plus, ][.",
         "Automatique choisit la machine qu'indique un disque WOZ, puis la première dont le firmware "
         "est dans system/pom2 : //e Enhanced, //e, //c, ][+, //c Plus, ][.",
         {{"auto", "Automatic", "Automatique"},
          {"iie-enhanced", "Apple //e Enhanced (65C02)", "Apple //e Enhanced (65C02)"},
          {"iie", "Apple //e (6502)", "Apple //e (6502)"},
          {"iiplus", "Apple ][+", "Apple ][+"},
          {"ii", "Apple ][ (1977)", "Apple ][ (1977)"},
          {"iic", "Apple //c", "Apple //c"},
          {"iic-plus", "Apple //c Plus", "Apple //c Plus"}}},
        {"pom2_video_standard", "system", "Video standard (restart)", "Standard vidéo (redémarrage)",
         "NTSC is 60 Hz at 1.0227 MHz. PAL is the European 50 Hz machine at 1.0156 MHz, needed by "
         "French Touch demos. Automatic selects PAL for DIX.",
         "NTSC : 60 Hz à 1,0227 MHz. PAL : la machine européenne à 50 Hz et 1,0156 MHz, nécessaire "
         "aux démos French Touch. Automatique choisit PAL pour DIX.",
         {{"auto", "Automatic", "Automatique"}, {"ntsc", "NTSC (60 Hz)", "NTSC (60 Hz)"},
          {"pal", "PAL (50 Hz)", "PAL (50 Hz)"}}},
        {"pom2_cpu", "system", "Processor (restart)", "Processeur (redémarrage)",
         "Replace the machine's 6502 on a ][, ][+ or //e. The //c family keeps its soldered 65C02.",
         "Remplace le 6502 d'un ][, ][+ ou //e. Les //c gardent leur 65C02 soudé.",
         {{"auto", "Machine's own", "Celui de la machine"}, {"nmos", "NMOS 6502", "NMOS 6502"},
          {"cmos", "65C02", "65C02"}}},
        {"pom2_accelerator", "system", "Accelerator (restart)", "Accélérateur (redémarrage)",
         "A faster 6502 in the socket. Automatic gives the //c Plus its built-in 4 MHz. The Zip Chip runs "
         "at 4 MHz on a ][, ][+, //e or //c, the FASTChip up to 16.6 MHz on a //e only; programs can slow them, "
         "and Esc held at reset starts a //c Plus at 1 MHz.",
         "Un 6502 plus rapide dans le support. Automatique donne au //c Plus ses 4 MHz intégrés. La Zip "
         "Chip tourne à 4 MHz sur ][, ][+, //e ou //c, la FASTChip jusqu'à 16,6 MHz sur //e seulement ; les "
         "programmes peuvent les ralentir, et Échap maintenue au reset démarre un //c Plus à 1 MHz.",
         {{"auto", "Automatic", "Automatique"}, {"none", "None (1 MHz)", "Aucun (1 MHz)"},
          {"zip", "Zip Chip (4 MHz)", "Zip Chip (4 MHz)"}, {"fastchip", "FASTChip (16.6 MHz)", "FASTChip (16,6 MHz)"}}},
        {"pom2_ramworks", "system", "Auxiliary memory (restart)", "Mémoire auxiliaire (redémarrage)",
         "A RamWorks III in the //e's auxiliary slot: AppleWorks, ProDOS RAM disks and some demos use the "
         "extra banks. Save states grow with it.",
         "Une RamWorks III dans le slot auxiliaire du //e : AppleWorks, les RAM disks ProDOS et certaines "
         "démos utilisent les banques en plus. Les sauvegardes d'état grossissent avec elle.",
         {{"64k", "64 KiB (standard)", "64 Kio (standard)"}, {"256k", "RamWorks 256 KiB", "RamWorks 256 Kio"},
          {"512k", "RamWorks 512 KiB", "RamWorks 512 Kio"}, {"1m", "RamWorks 1 MiB", "RamWorks 1 Mio"},
          {"3m", "RamWorks 3 MiB", "RamWorks 3 Mio"}, {"8m", "RamWorks 8 MiB", "RamWorks 8 Mio"}}},
        {"pom2_clock", "system", "No-Slot Clock (restart)", "Horloge No-Slot Clock (redémarrage)",
         "A DS1216E clock under the ROM gives ProDOS and many programs the date. Emulated time starts at "
         "the host's date when the content loads and follows the machine, so save states and netplay "
         "replay the same date.",
         "Une horloge DS1216E sous la ROM donne la date à ProDOS et à de nombreux programmes. Le temps "
         "émulé part de la date de l'hôte au chargement et suit la machine : sauvegardes d'état et netplay "
         "retrouvent la même date.",
         {{"emulated", "Emulated time", "Temps émulé"}, {"host", "Host clock", "Horloge de l'hôte"},
          {"disabled", "Absent", "Absente"}}},
        {"pom2_dix_preset", "system", "DIX preset (restart)", "Préréglage DIX (redémarrage)",
         "French Touch's DIX anthology: a PAL //e Enhanced with a Mockingboard in slot 2 and a Le Chat "
         "Mauve RGB card. Automatic recognizes the published DIX images.",
         "L'anthologie DIX de French Touch : un //e Enhanced PAL avec Mockingboard en slot 2 et carte "
         "RVB Le Chat Mauve. Automatique reconnaît les images DIX publiées.",
         {{"auto", "Automatic", "Automatique"}, {"enabled", "Always", "Toujours"},
          {"disabled", "Never", "Jamais"}}},

        // ---- Video -----------------------------------------------------
        {"pom2_display", "video", "Display", "Affichage",
         "Composite modes reproduce the colours of an NTSC monitor. OpenEmulator and AppleWin decode "
         "the composite signal. The saturated NTSC mode is POM2's own: AppleWin's monitor decoding "
         "with stronger colour. Automatic uses the RGB card's monitor when one is present.",
         "Les modes composite reproduisent les couleurs d'un moniteur NTSC. OpenEmulator et AppleWin "
         "décodent le signal composite. Le mode NTSC saturé est propre à POM2 : le décodage moniteur "
         "d'AppleWin avec des couleurs plus fortes. Automatique utilise le moniteur de la carte RVB si "
         "elle est présente.",
         {{"auto", "Automatic", "Automatique"},
          {"composite", "Composite colour", "Couleur composite"},
          {"composite-medium", "Composite, medium colours", "Composite, couleurs moyennes"},
          {"composite-sharp", "Composite, sharp", "Composite, net"},
          {"composite-oe", "Composite signal (OpenEmulator)", "Signal composite (OpenEmulator)"},
          {"applewin-monitor", "NTSC monitor (AppleWin)", "Moniteur NTSC (AppleWin)"},
          {"applewin-tv", "NTSC television (AppleWin)", "Téléviseur NTSC (AppleWin)"},
          // The value keeps its old spelling (saved configurations); the
          // mode is POM2's own, not AppleWin's VT_COLOR_IDEALIZED.
          {"applewin-idealized", "NTSC saturated colours (POM2)", "NTSC, couleurs saturées (POM2)"},
          {"mono-white", "Monochrome white", "Monochrome blanc"},
          {"mono-green", "Monochrome green", "Monochrome vert"},
          {"mono-amber", "Monochrome amber", "Monochrome ambre"},
          {"rgb", "RGB (Le Chat Mauve card)", "RVB (carte Le Chat Mauve)"}}},
        // The values are the application's `pal_monitor` spellings
        // (BurstMonitor.h palMonitorKey), read back with palMonitorFromKey.
        {"pom2_pal_monitor", "video", "PAL monitor", "Moniteur PAL",
         "The monitor a PAL //e's composite picture is decoded by. The two differ only where TEXT and "
         "graphics share the screen. Only the JVC was photographed on a real machine.",
         "Le moniteur qui décode l'image composite d'un //e PAL. Les deux ne diffèrent que là où TEXT et "
         "graphisme partagent l'écran. Seul le JVC a été photographié sur une vraie machine.",
         {{"jvc_tm1010pn", "JVC TM-1010PN", "JVC TM-1010PN"},
          {"philips_cm8802", "Philips CM8802", "Philips CM8802"}}},
        {"pom2_cross_colour", "video", "PAL cross-colour", "Cross-colour PAL",
         "The fine coloured texture of a PAL //e line whose luminance still carries the dot pattern. "
         "50% is the model's figure; its real strength was not measured.",
         "La fine texture colorée d'une ligne de //e PAL dont la luminance porte encore les points. "
         "50 % est la valeur du modèle ; son intensité réelle n'a pas été mesurée.",
         percent(0, 100, 25, 50)},
        {"pom2_rgb_card", "video", "Le Chat Mauve RGB card (restart)", "Carte RVB Le Chat Mauve (redémarrage)",
         "The Féline in slot 7 of a //e, the RGB adapter on a //c. Its RGB monitor shows double "
         "hi-res without colour fringes.",
         "La Féline en slot 7 d'un //e, l'adaptateur RVB sur un //c. Son moniteur RVB affiche "
         "la double haute résolution sans franges de couleur.",
         {{"auto", "Automatic (DIX)", "Automatique (DIX)"}, {"disabled", "Absent", "Absente"},
          {"enabled", "Installed", "Installée"}}},
        {"pom2_frameskip", "video", "Frameskip", "Saut d'images",
         "Skip drawing a frame when RetroArch's audio buffer runs low, so a slow device (a Raspberry Pi, a "
         "phone) keeps the sound whole. The machine runs every frame either way. Threshold skips below the "
         "level set next.",
         "Ne dessine pas une image quand le tampon audio de RetroArch se vide, pour qu'un appareil lent "
         "(Raspberry Pi, téléphone) garde un son continu. La machine exécute toutes les images dans tous les "
         "cas. Seuil saute en dessous du niveau réglé ci-dessous.",
         {{"disabled", "Off", "Désactivé"}, {"auto", "Automatic", "Automatique"},
          {"manual", "Threshold", "Seuil"}}},
        {"pom2_frameskip_threshold", "video", "Frameskip threshold (%)", "Seuil du saut d'images (%)",
         "Audio buffer level under which a frame is not drawn.",
         "Niveau du tampon audio sous lequel une image n'est pas dessinée.",
         {{"33", "33", "33"}, {"15", "15", "15"}, {"20", "20", "20"}, {"25", "25", "25"}, {"30", "30", "30"},
          {"40", "40", "40"}, {"50", "50", "50"}, {"60", "60", "60"}}},

        // ---- Audio -----------------------------------------------------
        {"pom2_mockingboard", "audio", "Sound card (restart)", "Carte son (redémarrage)",
         "A Mockingboard: two AY-3-8910 sound chips in stereo, the speech model adds an SSI263; on a //c, "
         "the Mockingboard 4c. Or a Phasor: four AY-3-8910s and two SSI263s, Mockingboard-compatible "
         "until a program switches it (not on a //c).",
         "Un Mockingboard : deux puces son AY-3-8910 en stéréo, le modèle à voix ajoute un SSI263 ; sur un "
         "//c, le Mockingboard 4c. Ou une Phasor : quatre AY-3-8910 et deux SSI263, compatible Mockingboard "
         "jusqu'à ce qu'un programme la bascule (pas sur un //c).",
         {{"ac", "Mockingboard A/C", "Mockingboard A/C"},
          {"sound2", "Mockingboard with speech (SSI263)", "Mockingboard avec voix (SSI263)"},
          {"megaaudio", "MEGA Audio (FPGA 6522, IRQ one cycle late)", "MEGA Audio (6522 FPGA, IRQ en retard d'un cycle)"},
          {"phasor", "Phasor (Applied Engineering)", "Phasor (Applied Engineering)"},
          {"disabled", "Absent", "Absent"}}},
        {"pom2_mockingboard_slot", "audio", "Mockingboard slot (restart)", "Slot du Mockingboard (redémarrage)",
         "Most programs look for it in slot 4. Automatic uses slot 2 when the mouse or DIX takes slot 4.",
         "La plupart des programmes le cherchent en slot 4. Automatique prend le slot 2 quand la souris "
         "ou DIX occupe le slot 4.",
         {{"auto", "Automatic", "Automatique"}, {"4", "Slot 4", "Slot 4"}, {"5", "Slot 5", "Slot 5"},
          {"2", "Slot 2", "Slot 2"}, {"1", "Slot 1", "Slot 1"}, {"7", "Slot 7", "Slot 7"}}},
        {"pom2_midi", "audio", "MIDI card (restart)", "Carte MIDI (redémarrage)",
         "A Passport MIDI Interface in a free slot (2 first): what a program plays on it goes to "
         "RetroArch's MIDI output (Settings > Audio > MIDI). Not on a //c.",
         "Une Passport MIDI Interface dans un slot libre (le 2 d'abord) : ce qu'un programme y joue va à la "
         "sortie MIDI de RetroArch (Réglages > Audio > MIDI). Pas sur un //c.",
         {{"disabled", "Absent", "Absente"}, {"passport", "Passport MIDI Interface", "Passport MIDI Interface"}}},
        {"pom2_speaker_volume", "audio", "Speaker volume", "Volume du haut-parleur",
         "The Apple II's built-in speaker.", "Le haut-parleur intégré de l'Apple II.",
         percent(0, 200, 10, 100)},
        {"pom2_mockingboard_volume", "audio", "Mockingboard volume", "Volume du Mockingboard",
         nullptr, nullptr, percent(0, 200, 10, 100)},
        {"pom2_drive_sounds", "audio", "Disk drive sounds (restart)", "Bruits des lecteurs (redémarrage)",
         "The motor, head steps and door of the drives, from MAME's samples in system/pom2/floppy_samples. "
         "With run-ahead each step is heard once; a loaded state picks up the drive's motor.",
         "Le moteur, les pas de tête et la porte des lecteurs, d'après les échantillons de MAME dans "
         "system/pom2/floppy_samples. Avec le run-ahead chaque pas s'entend une fois ; une sauvegarde chargée "
         "reprend le moteur du lecteur.",
         {{"disabled", "Off", "Désactivés"}, {"enabled", "On", "Activés"}}},
        {"pom2_drive_sound_volume", "audio", "Disk drive sound volume", "Volume des bruits de lecteur",
         nullptr, nullptr, percent(0, 200, 10, 100)},

        // ---- Input -----------------------------------------------------
        {"pom2_paddle_deadzone", "input", "Analog dead zone", "Zone morte analogique",
         "Stick travel ignored around the centre.", "Course du stick ignorée autour du centre.",
         {{"12.5%", nullptr, nullptr}, {"0%", nullptr, nullptr}, {"5%", nullptr, nullptr},
          {"10%", nullptr, nullptr}, {"15%", nullptr, nullptr}, {"20%", nullptr, nullptr},
          {"25%", nullptr, nullptr}, {"30%", nullptr, nullptr}}},
        {"pom2_paddle_sensitivity", "input", "Analog sensitivity", "Sensibilité analogique",
         "Above 100% the paddle reaches its end before the stick does.",
         "Au-delà de 100 %, le paddle atteint sa butée avant le stick.",
         percent(50, 200, 25, 100)},
        {"pom2_joystick_axes", "input", "Joystick axes", "Axes du joystick", nullptr, nullptr,
         {{"normal", "Normal", "Normaux"}, {"invert-x", "Invert X", "X inversé"},
          {"invert-y", "Invert Y", "Y inversé"}, {"invert-both", "Invert X and Y", "X et Y inversés"},
          {"swap", "Swap X and Y", "X et Y échangés"}}},
        {"pom2_swap_buttons", "input", "Swap joystick buttons", "Échanger les boutons du joystick",
         "Exchange button 0 (B) and button 1 (A).", "Échange le bouton 0 (B) et le bouton 1 (A).",
         {{"disabled", "No", "Non"}, {"enabled", "Yes", "Oui"}}},
        {"pom2_alt_apple_keys", "input", "Alt keys are the Apple keys", "Touches Alt = touches Pomme",
         "Left Alt presses Open Apple and right Alt Solid Apple, which are also joystick buttons 0 and 1.",
         "Alt gauche appuie sur Pomme ouverte et Alt droite sur Pomme pleine, qui sont aussi les boutons 0 et 1.",
         {{"enabled", "Yes", "Oui"}, {"disabled", "No", "Non"}}},
        {"pom2_uppercase", "input", "Uppercase keyboard", "Clavier en majuscules",
         "The ][ and ][+ have no lowercase. Many //e games expect Caps Lock.",
         "Les ][ et ][+ n'ont pas de minuscules. Beaucoup de jeux //e attendent le verrouillage majuscule.",
         {{"auto", "Automatic (][ and ][+)", "Automatique (][ et ][+)"}, {"enabled", "Always", "Toujours"},
          {"disabled", "Never", "Jamais"}}},
        {"pom2_pad_profile", "input", "Game pad profiles", "Profils de manette par jeu",
         "A known keyboard game gets its keys on the RetroPad (the controls menu names them). A game "
         "that plays with a joystick keeps the D-pad and B/A on the joystick, and gets only its other "
         "keys. Applies when port 1 is the Apple II joystick.",
         "Un jeu au clavier connu reçoit ses touches sur la RetroPad (le menu des commandes les nomme). "
         "Un jeu qui se joue au joystick garde la croix et B/A sur le joystick, et ne reçoit que ses "
         "autres touches. S'applique quand le port 1 est le joystick Apple II.",
         {{"auto", "Automatic", "Automatique"}, {"disabled", "Off", "Désactivé"}}},
        {"pom2_mouse", "input", "AppleMouse in slot 4 (restart)", "AppleMouse en slot 4 (redémarrage)",
         "Needs mouse_341-0270-c.bin in system/pom2. The //c has its mouse built in.",
         "Demande mouse_341-0270-c.bin dans system/pom2. Le //c a sa souris intégrée.",
         {{"disabled", "Absent", "Absente"}, {"enabled", "Installed", "Installée"}}},
        {"pom2_mouse_model", "input", "AppleMouse model (restart)", "Modèle d'AppleMouse (redémarrage)",
         "The card's microcontroller runs Apple's firmware when mouse_341-0269.bin is present, or "
         "AppleWin's model of it.",
         "Le microcontrôleur de la carte exécute le firmware d'Apple quand mouse_341-0269.bin est "
         "présent, ou le modèle d'AppleWin.",
         {{"auto", "Automatic", "Automatique"}, {"mcu", "Apple MCU firmware", "Firmware MCU d'Apple"},
          {"hle", "AppleWin model", "Modèle AppleWin"}}},
        {"pom2_mouse_speed", "input", "Mouse speed", "Vitesse de la souris", nullptr, nullptr,
         percent(25, 300, 25, 100)},

        // ---- Disks -----------------------------------------------------
        {"pom2_fast_disk_loading", "media", "Fast disk loading", "Chargement rapide des disques",
         "Run up to twelve frames per frontend frame while a floppy is read.",
         "Exécute jusqu'à douze trames par trame affichée pendant la lecture d'une disquette.",
         {{"enabled", "Enabled", "Activé"}, {"disabled", "Original drive timing", "Vitesse d'origine"}}},
        {"pom2_drive2", "media", "Disk II drive 2 (restart)", "Lecteur 2 du Disk II (redémarrage)",
         "Put the playlist's next 5.25-inch disk in drive 2 at start, for games that use two drives "
         "(Ultima, Wizardry, The Bard's Tale).",
         "Met le disque 5.25 suivant de la playlist dans le lecteur 2 au démarrage, pour les jeux à deux "
         "lecteurs (Ultima, Wizardry, The Bard's Tale).",
         {{"empty", "Empty", "Vide"}, {"next", "Next disk of the playlist", "Disque suivant de la playlist"}}},
        {"pom2_disk_control_drive", "media", "Disc Control drive", "Lecteur de Disc Control",
         "The drive that Quick Menu > Disc Control and the R3 button eject and load. Drive 2 takes 5.25-inch disks.",
         "Le lecteur qu'éjectent et chargent Menu rapide > Disc Control et le bouton R3. Le lecteur 2 prend "
         "les disques 5.25.",
         {{"1", "Drive 1", "Lecteur 1"}, {"2", "Drive 2", "Lecteur 2"}}},
        {"pom2_write_protect", "media", "Write-protect every disk", "Protéger tous les disques en écriture",
         "Disks always mount read-only and no private copy is made. Applies to the next disk inserted.",
         "Les disques sont montés en lecture seule, sans copie privée. S'applique au prochain disque inséré.",
         {{"disabled", "No", "Non"}, {"enabled", "Yes", "Oui"}}},
        {"pom2_autosave_interval", "media", "Disk save interval", "Intervalle de sauvegarde des disques",
         "How often guest writes reach the private disk copy.",
         "Fréquence à laquelle les écritures du programme atteignent la copie privée du disque.",
         {{"5", "5 seconds", "5 secondes"}, {"1", "1 second", "1 seconde"}, {"2", "2 seconds", "2 secondes"},
          {"10", "10 seconds", "10 secondes"}, {"30", "30 seconds", "30 secondes"}}},
        {"pom2_disk2_firmware", "media", "Disk II firmware (restart)", "Firmware Disk II (redémarrage)",
         "Apple's boot PROM and sequencer ROM when disk2.rom and diskii_p6.rom are present, or POM2's own.",
         "La PROM de démarrage et le séquenceur d'Apple si disk2.rom et diskii_p6.rom sont présents, "
         "sinon ceux de POM2.",
         {{"auto", "Apple's when present", "Celui d'Apple si présent"},
          {"pom2", "POM2's own", "Celui de POM2"}}},
    };
    return table;
}

// Each language's libretro structures, built once from the table.
struct Built {
    std::vector<retro_core_option_v2_category> categories;
    std::vector<retro_core_option_v2_definition> definitions;
    retro_core_options_v2 options{};
};

Built build(bool french)
{
    Built built;
    for (const auto& category : kCategories)
        built.categories.push_back({category.key, french ? category.fr : category.en,
                                    french ? category.infoFr : category.infoEn});
    built.categories.push_back({nullptr, nullptr, nullptr});
    for (const auto& option : options()) {
        retro_core_option_v2_definition definition{};
        definition.key = option.key;
        definition.desc = french ? option.fr : option.en;
        definition.info = french ? option.infoFr : option.infoEn;
        definition.category_key = option.category;
        std::size_t i = 0;
        for (const auto& choice : option.choices) {
            if (i + 1 >= RETRO_NUM_CORE_OPTION_VALUES_MAX) break;
            definition.values[i++] = {choice.value, french && choice.fr ? choice.fr : choice.en};
        }
        definition.values[i] = {nullptr, nullptr};
        definition.default_value = option.choices.front().value;
        built.definitions.push_back(definition);
    }
    built.definitions.push_back({});
    built.options = {built.categories.data(), built.definitions.data()};
    return built;
}

const Option* findOption(std::string_view key)
{
    for (const auto& option : options())
        if (key == option.key) return &option;
    return nullptr;
}

bool hasOptionVersion2 = false;

// What SET_CORE_OPTIONS_DISPLAY last told the frontend (-1: nothing yet).
// At namespace scope, so registerCoreOptions can forget it: a frontend that
// links the core statically registers again in the same process, and its
// fresh menu shows every option until told otherwise.
int lastMouse = -1;
int lastBoard = -1;
int lastDrive = -1;
int lastSkip = -1;

} // namespace

float percentValue(std::string_view text, float fallback)
{
    // Frontends use a decimal point even when the process locale uses a comma.
    if (!text.empty() && text.back() == '%') text.remove_suffix(1);
    double number = 0, scale = 1;
    bool decimal = false, digit = false;
    for (char c : text) {
        if (c == '.' && !decimal) { decimal = true; continue; }
        if (c < '0' || c > '9') return fallback;
        digit = true;
        if (decimal) { scale *= 0.1; number += (c - '0') * scale; }
        else number = number * 10 + (c - '0');
        if (number > 1000) return fallback;
    }
    return digit ? static_cast<float>(number / 100) : fallback;
}

void forEachOptionValue(void (*visit)(const char* key, const char* value, void* context), void* context)
{
    for (const auto& option : options())
        for (const auto& choice : option.choices) visit(option.key, choice.value, context);
}

void registerCoreOptions(retro_environment_t environment)
{
    unsigned version = 0;
    lastMouse = lastBoard = lastDrive = lastSkip = -1;
    hasOptionVersion2 = environment(RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION, &version) && version >= 2;
    if (hasOptionVersion2) {
        static Built english = build(false);
        static Built french = build(true);
        unsigned language = RETRO_LANGUAGE_ENGLISH;
        environment(RETRO_ENVIRONMENT_GET_LANGUAGE, &language);
        retro_core_options_v2_intl intl{&english.options,
                                        language == RETRO_LANGUAGE_FRENCH ? &french.options : nullptr};
        // The result says whether the frontend shows categories, not whether
        // it took the options: a v2 frontend always does.
        environment(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2_INTL, &intl);
        return;
    }

    // Version 0: "Description; default|value|value".
    static std::vector<std::string> text;
    static std::vector<retro_variable> variables;
    if (variables.empty()) {
        for (const auto& option : options()) {
            std::string entry = std::string(option.en) + "; ";
            for (std::size_t i = 0; i < option.choices.size(); ++i)
                entry += (i ? "|" : "") + std::string(option.choices[i].value);
            text.push_back(std::move(entry));
        }
        for (std::size_t i = 0; i < options().size(); ++i)
            variables.push_back({options()[i].key, text[i].c_str()});
        variables.push_back({nullptr, nullptr});
    }
    environment(RETRO_ENVIRONMENT_SET_VARIABLES, variables.data());
}

std::string_view coreOption(retro_environment_t environment, const char* key)
{
    retro_variable variable{key, nullptr};
    if (environment && environment(RETRO_ENVIRONMENT_GET_VARIABLE, &variable) && variable.value) {
        // A value the table does not list (an old configuration file) is the default.
        const auto* option = findOption(key);
        if (!option) return variable.value;
        for (const auto& choice : option->choices)
            if (std::strcmp(choice.value, variable.value) == 0) return choice.value;
    }
    const auto* option = findOption(key);
    return option ? std::string_view(option->choices.front().value) : std::string_view{};
}

bool updateOptionVisibility(retro_environment_t environment)
{
    if (!environment || !hasOptionVersion2) return false;
    const bool slotted = coreOption(environment, "pom2_machine").substr(0, 3) != "iic";
    const bool card = slotted && coreOption(environment, "pom2_mouse") == "enabled";
    const int mouse = !slotted ? 2 : card ? 1 : 0;
    const bool board = coreOption(environment, "pom2_mockingboard") != "disabled";
    const bool drive = coreOption(environment, "pom2_drive_sounds") == "enabled";
    const bool threshold = coreOption(environment, "pom2_frameskip") == "manual";
    if (mouse == lastMouse && int(board) == lastBoard && int(drive) == lastDrive &&
        int(threshold) == lastSkip) return false;
    lastSkip = threshold;
    lastMouse = mouse;
    lastBoard = board;
    lastDrive = drive;
    const auto show = [&](const char* key, bool visible) {
        retro_core_option_display display{key, visible};
        environment(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY, &display);
    };
    show("pom2_midi", slotted);
    show("pom2_mouse_model", card);
    show("pom2_mouse_speed", mouse != 0);
    show("pom2_mockingboard_slot", board);
    show("pom2_mockingboard_volume", board);
    show("pom2_drive_sound_volume", coreOption(environment, "pom2_drive_sounds") == "enabled");
    show("pom2_frameskip_threshold", threshold);
    return true;
}

} // namespace pom2::libretro
