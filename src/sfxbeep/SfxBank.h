// Pom1 Apple 1 Emulator
// Copyright (C) 2000-2026 Verhille Arnaud
//
// The first 50 cues mirror the original beep_sfx_bank50.inc catalogue.
// Additional POM2 cues follow in the same period/length byte format.

#ifndef SFXBEEP_SFX_BANK_H
#define SFXBEEP_SFX_BANK_H

namespace sfxbeep {

inline const char* kSfxBank =
    // pickups / rewards
    "sfx_coin:\n .byte $60,$18\n .byte $40,$28\n .byte $00,$00\n"
    "sfx_coin2:\n .byte $50,$14\n .byte $38,$24\n .byte $00,$00\n"
    "sfx_pickup:\n .byte $70,$10\n .byte $50,$10\n .byte $38,$18\n .byte $00,$00\n"
    "sfx_powerup:\n .byte $80,$0C\n .byte $60,$0C\n .byte $48,$0C\n .byte $38,$0C\n .byte $28,$18\n .byte $00,$00\n"
    "sfx_oneup:\n .byte $60,$10\n .byte $48,$10\n .byte $38,$10\n .byte $30,$20\n .byte $00,$00\n"
    // shots / lasers
    "sfx_laser:\n .byte $18,$06\n .byte $22,$06\n .byte $2C,$06\n .byte $36,$06\n .byte $40,$06\n .byte $4A,$06\n .byte $00,$00\n"
    "sfx_laser2:\n .byte $14,$05\n .byte $20,$05\n .byte $2C,$05\n .byte $38,$05\n .byte $44,$05\n .byte $00,$00\n"
    "sfx_shoot:\n .byte $20,$08\n .byte $30,$08\n .byte $44,$08\n .byte $00,$00\n"
    "sfx_zap:\n .byte $16,$08\n .byte $30,$08\n .byte $60,$06\n .byte $00,$00\n"
    "sfx_blaster:\n .byte $1C,$06\n .byte $28,$06\n .byte $34,$06\n .byte $40,$0A\n .byte $00,$00\n"
    // explosions / impacts
    "sfx_explosion:\n .byte $A0,$18\n .byte $C0,$18\n .byte $E0,$20\n .byte $F0,$28\n .byte $00,$00\n"
    "sfx_boom:\n .byte $B0,$20\n .byte $D0,$20\n .byte $F0,$30\n .byte $00,$00\n"
    "sfx_hit:\n .byte $70,$18\n .byte $00,$04\n .byte $90,$20\n .byte $00,$00\n"
    "sfx_hurt:\n .byte $50,$08\n .byte $70,$08\n .byte $90,$10\n .byte $00,$00\n"
    "sfx_damage:\n .byte $40,$06\n .byte $80,$06\n .byte $40,$06\n .byte $80,$0C\n .byte $00,$00\n"
    // movement
    "sfx_jump:\n .byte $70,$08\n .byte $58,$08\n .byte $44,$08\n .byte $34,$08\n .byte $00,$00\n"
    "sfx_hop:\n .byte $60,$06\n .byte $48,$06\n .byte $38,$0A\n .byte $00,$00\n"
    "sfx_bounce:\n .byte $50,$08\n .byte $38,$08\n .byte $50,$08\n .byte $00,$00\n"
    "sfx_land:\n .byte $60,$08\n .byte $90,$08\n .byte $C0,$10\n .byte $00,$00\n"
    "sfx_thud:\n .byte $A0,$10\n .byte $D0,$18\n .byte $00,$00\n"
    "sfx_step:\n .byte $80,$06\n .byte $A0,$08\n .byte $00,$00\n"
    // UI / menu
    "sfx_click:\n .byte $40,$04\n .byte $00,$00\n"
    "sfx_select:\n .byte $50,$08\n .byte $38,$0C\n .byte $00,$00\n"
    "sfx_confirm:\n .byte $48,$0A\n .byte $30,$14\n .byte $00,$00\n"
    "sfx_cancel:\n .byte $38,$0A\n .byte $58,$14\n .byte $00,$00\n"
    "sfx_deny:\n .byte $90,$0C\n .byte $00,$06\n .byte $90,$0C\n .byte $00,$00\n"
    "sfx_error:\n .byte $A0,$10\n .byte $B0,$10\n .byte $A0,$10\n .byte $00,$00\n"
    "sfx_blip:\n .byte $30,$06\n .byte $00,$00\n"
    "sfx_beep:\n .byte $40,$10\n .byte $00,$00\n"
    // bells / tones
    "sfx_ding:\n .byte $28,$0C\n .byte $20,$14\n .byte $00,$00\n"
    "sfx_bell:\n .byte $30,$08\n .byte $24,$08\n .byte $30,$08\n .byte $24,$18\n .byte $00,$00\n"
    "sfx_chime:\n .byte $2C,$0A\n .byte $22,$0A\n .byte $1C,$14\n .byte $00,$00\n"
    // alarms / warnings
    "sfx_alarm:\n .byte $30,$10\n .byte $48,$10\n .byte $30,$10\n .byte $48,$10\n .byte $00,$00\n"
    "sfx_siren:\n .byte $40,$18\n .byte $60,$18\n .byte $40,$18\n .byte $60,$18\n .byte $00,$00\n"
    "sfx_warning:\n .byte $50,$0C\n .byte $70,$0C\n .byte $50,$0C\n .byte $70,$0C\n .byte $00,$00\n"
    "sfx_buzz:\n .byte $60,$04\n .byte $68,$04\n .byte $60,$04\n .byte $68,$04\n .byte $60,$04\n .byte $68,$04\n .byte $00,$00\n"
    // sci-fi
    "sfx_teleport:\n .byte $80,$06\n .byte $60,$06\n .byte $48,$06\n .byte $38,$06\n .byte $2C,$06\n .byte $20,$06\n .byte $18,$0A\n .byte $00,$00\n"
    "sfx_warp:\n .byte $20,$06\n .byte $40,$06\n .byte $60,$06\n .byte $40,$06\n .byte $20,$0A\n .byte $00,$00\n"
    "sfx_charge:\n .byte $A0,$0C\n .byte $80,$0C\n .byte $60,$0C\n .byte $48,$0C\n .byte $34,$18\n .byte $00,$00\n"
    "sfx_thrust:\n .byte $90,$08\n .byte $94,$08\n .byte $90,$08\n .byte $94,$08\n .byte $00,$00\n"
    "sfx_engine:\n .byte $B0,$0C\n .byte $B8,$0C\n .byte $B0,$0C\n .byte $B8,$0C\n .byte $00,$00\n"
    // magic / sparkle
    "sfx_heal:\n .byte $50,$10\n .byte $40,$10\n .byte $34,$18\n .byte $00,$00\n"
    "sfx_magic:\n .byte $30,$06\n .byte $24,$06\n .byte $30,$06\n .byte $24,$06\n .byte $1C,$0C\n .byte $00,$00\n"
    "sfx_sparkle:\n .byte $20,$05\n .byte $18,$05\n .byte $20,$05\n .byte $18,$0A\n .byte $00,$00\n"
    // water / nature
    "sfx_bubble:\n .byte $60,$06\n .byte $48,$06\n .byte $38,$06\n .byte $00,$00\n"
    "sfx_splash:\n .byte $40,$06\n .byte $70,$06\n .byte $50,$06\n .byte $80,$0A\n .byte $00,$00\n"
    "sfx_chirp:\n .byte $28,$05\n .byte $1C,$08\n .byte $00,$00\n"
    "sfx_ricochet:\n .byte $18,$05\n .byte $28,$05\n .byte $18,$05\n .byte $28,$08\n .byte $00,$00\n"
    // fail / end
    "sfx_death:\n .byte $30,$0A\n .byte $40,$0A\n .byte $50,$0A\n .byte $70,$0A\n .byte $A0,$0A\n .byte $E0,$18\n .byte $00,$00\n"
    "sfx_gameover:\n .byte $40,$18\n .byte $00,$06\n .byte $50,$18\n .byte $00,$06\n .byte $70,$18\n .byte $00,$06\n .byte $A0,$28\n .byte $00,$00\n"

    // Percussion and machinery
    "sfx_heartbeat:\n .byte 220,36, 0,85, 250,22, 0,210, 220,36, 0,85, 250,22, 0,0\n"
    "sfx_ratchet:\n .byte 82,7, 0,46, 76,7, 0,36, 70,7, 0,26, 64,7, 0,16, 58,7, 0,7, 52,7, 0,0\n"
    "sfx_steam_valve:\n .byte 15,21, 33,9, 12,33, 42,15, 17,19, 51,12, 24,27, 85,9, 43,16, 145,11, 0,0\n"
    "sfx_clockwork:\n .byte 37,15, 0,120, 158,13, 0,120, 37,15, 0,120, 158,13, 0,0\n"
    // Signals and ambience
    "sfx_morse_sos:\n .byte 108,70, 0,32, 108,70, 0,32, 108,70, 0,96, "
    "108,210, 0,32, 108,210, 0,32, 108,210, 0,96, 108,70, 0,32, 108,70, 0,32, 108,70, 0,0\n"
    "sfx_sonar_echo:\n .byte 46,220, 0,155, 46,95, 0,155, 46,35, 0,0\n"
    "sfx_cricket:\n .byte 26,92, 0,10, 23,96, 0,10, 26,92, 0,140, 26,92, 0,10, 23,96, 0,10, 26,92, 0,0\n"
    "sfx_water_drop:\n .byte 158,8, 118,12, 86,16, 61,24, 43,35, 32,40, 0,165, 190,8, 120,12, 72,20, 0,0\n"
    // Musical cues
    "sfx_door_chime:\n .byte 94,220, 0,23, 119,255, 119,165, 0,0\n"
    "sfx_triplet_fill:\n .byte 182,35, 0,18, 182,35, 0,18, 182,35, 0,35, 132,55, 0,24, 220,90, 0,0\n"
    "sfx_minor_arpeggio:\n .byte 191,65, 160,78, 126,99, 94,132, 0,30, 126,140, 160,180, 0,0\n"
    "sfx_victory_fanfare:\n .byte 126,114, 0,16, 126,66, 0,16, 97,148, 77,190, 62,230, 62,160, 0,0\n"

    // Everyday sounds: a shutter and its return, a carriage bell and lever.
    "sfx_camera_shutter:\n .byte 25,8, 118,5, 226,12, 0,44, 153,9, 64,6, 0,0\n"
    "sfx_typewriter_return:\n .byte 34,240, 0,48, 155,5, 32,3, 140,5, 35,3, 125,5, 39,3, "
    "111,6, 45,3, 98,6, 0,11, 243,20, 0,0\n"
    // A pinball rattling between bumpers, and a marble settling on a hard floor.
    "sfx_pinball_bumpers:\n .byte 195,24, 55,92, 0,62, 177,20, 42,115, 0,27, 216,23, 71,102, 0,0\n"
    "sfx_marble_bounce:\n .byte 69,23, 0,176, 69,20, 0,114, 69,17, 0,75, 69,14, "
    "0,49, 69,11, 0,32, 69,8, 0,20, 69,5, 0,12, 69,3, 0,0\n"
    // Breath-length phrases and irregular little impacts.
    "sfx_cuckoo:\n .byte 116,184, 0,18, 147,208, 0,190, 116,172, 0,18, 147,212, 0,0\n"
    "sfx_rain_on_tin:\n .byte 44,9, 0,81, 102,7, 0,13, 61,10, 0,50, 37,9, 0,7, "
    "85,12, 0,92, 55,8, 0,22, 111,7, 0,33, 49,10, 0,0\n"
    // A slow theremin vibrato and a modem switching between mark and space.
    "sfx_theremin:\n .byte 167,64, 144,72, 125,80, 110,90, 97,110, 93,57, 97,57, "
    "101,57, 97,57, 93,57, 97,57, 101,57, 110,82, 125,62, 146,40, 0,0\n"
    "sfx_modem_connect:\n .byte 78,240, 0,45, 43,255, 43,200, 0,18, 78,28, 43,50, "
    "78,14, 43,24, 78,29, 43,25, 78,14, 43,73, 78,14, 43,48, 78,42, 0,0\n";

}  // namespace sfxbeep

#endif  // SFXBEEP_SFX_BANK_H
