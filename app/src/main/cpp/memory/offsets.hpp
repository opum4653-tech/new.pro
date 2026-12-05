#pragma once
// ============================================================================
// ISOLATED PER-GAME MEMORY OFFSET PROFILES (ARM64)
// 1. FFMAX       -> com.dts.freefiremax (Global / Standard FF MAX)
// 2. FFMAX_INDIA -> com.garena.game.ffi  (Verified from NINMODS_DUMP dump.cs)
// ============================================================================
#include <cstdint>

enum GameVariant : uint8_t {
    VARIANT_NONE  = 0,
    VARIANT_FFMAX = 1,
    VARIANT_FFI   = 2
};

namespace Offsets {
    namespace Dict {
        constexpr uintptr_t Entries     = 0x18;
        constexpr uintptr_t Count       = 0x20;
        constexpr uintptr_t ArrayHeader = 0x20;
        constexpr uintptr_t EntryStride = 0x18;
    }

    namespace Camera {
        constexpr uintptr_t IntPtr = 0x10;
        constexpr uintptr_t Matrix = 0x100;
    }

    namespace HP {
        constexpr uintptr_t List  = 0x10;
        constexpr uintptr_t Entry = 0x20;
        constexpr uintptr_t Value = 0x18;
    }

    struct OffsetProfile {
        GameVariant variant;
        const char* tag;
        const char* packageName;

        // GameFacade resolution: static BSS offsets (FFMAX) or runtime ADRP+LDR method RVAs (FFI)
        uintptr_t   gameFacade;
        uintptr_t   gameFacadeAlt;
        uint64_t    facadeMethodRvas[3];
        uintptr_t   gameFacadeP2;

        // Match & BaseGame
        uintptr_t   baseGameMatch;
        uintptr_t   matchIsRunning;
        uintptr_t   matchPlayerDict;
        uintptr_t   matchLocalPlayer;
        uintptr_t   cameraBase;

        // Player Entity
        uintptr_t   playerRotation;
        uintptr_t   playerHeadTF;
        uintptr_t   playerFootTF;
        uintptr_t   playerCamera;
        uintptr_t   playerIsFiring;
        uintptr_t   playerHP;
        uintptr_t   playerIsDead;
        uintptr_t   playerAvatar;
        uintptr_t   playerIsBot;
        uintptr_t   playerName;
        uintptr_t   playerNameAlt;
        uintptr_t   playerWeapon;

        // Knocked state paths (only fields belonging to the active binary are non-zero)
        uintptr_t   playerPhyXData;
        uintptr_t   playerPhyXMaybeDead;
        uintptr_t   playerPhyXIsKnocked;
        uintptr_t   playerShadowState;
        uintptr_t   playerShadowXPose;
        uintptr_t   playerKnockedBleed;

        // Weapon, Avatar, Camera
        uintptr_t   weaponIsSight;
        uintptr_t   avatarUma;
        uintptr_t   umaVisible;
        uintptr_t   umaData;
        uintptr_t   umaDataTeammate;
        uintptr_t   cameraFollow;
        uintptr_t   cameraFollowAlt;
    };

    // Profile 1: Free Fire MAX (com.dts.freefiremax) — strictly isolated, unmodified verified offsets
    inline constexpr OffsetProfile kProfileFFMax {
        VARIANT_FFMAX,
        "FFMAX",
        "com.dts.freefiremax",

        0xAD68E18,
        0xAD6DC18,
        { 0, 0, 0 },
        0xB8,

        0x90,
        0xCC,
        0xC0,
        0xD8,
        0xD8,

        0x61C,
        0x6A8,
        0x6F0,
        0x698,
        0x850,
        0x70,
        0x7C,
        0x778,
        0x4A8,
        0x498,
        0,
        0x608,

        0x1D60,
        0x20,
        0x10,
        0x24C0,
        0x80,
        0,

        0x8A0,
        0x138,
        0x101,
        0x28,
        0x81,
        0x20,
        0x30
    };

    // Profile 2: Free Fire MAX India (com.garena.game.ffi) — verified from NINMODS_DUMP\dump.cs
    inline constexpr OffsetProfile kProfileFFMaxIndia {
        VARIANT_FFI,
        "FFI",
        "com.garena.game.ffi",

        0,
        0,
        // GameFacade$$CurrentMatch, GameFacade$$SetCurrentGame, GameFacade$$CurrentLocalPlayer
        { 0x71b8488, 0x71b5940, 0x71b8884 },
        0xB8,

        0x90,       // MatchGame.m_Match
        0xCC,       // JMAGGLCNGIG.LOEPAKMFNJO
        0xC0,       // MatchGame.m_ReplicationEntitis
        0xD8,       // JMAGGLCNGIG.MHJCLOPOBAA (localPlayer)
        0xD8,       // MatchGame.m_CameraControllerManager

        0x614,      // Player.<AKKPEKIHGAH>k__BackingField (AimRotation Quaternion)
        0x6A0,      // Player.GBKFHDFCPMD (Head ITransformNode)
        0x6E8,      // Player.GMJLIMFHMAE (LeftToe ITransformNode)
        0x690,      // Player.AHNCPOJPPCL (FollowCamera)
        0x848,      // Player.<AHDLLHMLNFI>k__BackingField (isFiring)
        0x70,       // ReplicationEntity.m_PRIDataPool
        0x7C,       // AttackableEntity.CGJLEBOGBNP (isDead)
        0x770,      // Player.GGJOLDEEIEN (AvatarManager)
        0x4A0,      // Player.IsClientBot
        0x490,      // Player.BDHGDLFDHAL (NickName)
        0x498,      // Player.OriginalNickName fallback
        0x600,      // Player.ActiveUISightingWeapon

        0,          // 0x1D60 is a Single on FFI — do not read PhyXData
        0,
        0,
        0x24A8,     // PlayerNetwork.m_ShadowState (FCIFKKJNAJF)
        0x80,       // FCIFKKJNAJF.JDFKCAAFFKN (KOJPEFFGGIJ == 8 KnockDown)
        0x1258,     // Player.IsKnockedDownBleed

        0x8A0,      // HBIBDMMOOOK.JNGOKOIAFJN
        0x138,      // AvatarManager.LHEDBMJJOLM
        0x101,      // UmaAvatarSimple.IsVisible
        0x28,       // UMAAvatarBase.umaData
        0x81,       // UMAData.isTeammate
        0x30,       // CameraControllerBase.AFMGCAELKBD
        0x20        // CameraControllerBase.m_Manager / alt
    };

    inline const OffsetProfile* profile_for_variant(GameVariant v) {
        switch (v) {
            case VARIANT_FFMAX: return &kProfileFFMax;
            case VARIANT_FFI:   return &kProfileFFMaxIndia;
            default:            return nullptr;
        }
    }
}
