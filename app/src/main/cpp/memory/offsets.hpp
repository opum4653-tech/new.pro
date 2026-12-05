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

        0xAD68E18ULL,
        0xAD6DC18ULL,
        { 0ULL, 0ULL, 0ULL },
        0xB8ULL,

        0x90ULL,
        0xCCULL,
        0xC0ULL,
        0xD8ULL,
        0xD8ULL,

        0x61CULL,
        0x6A8ULL,
        0x6F0ULL,
        0x698ULL,
        0x850ULL,
        0x70ULL,
        0x7CULL,
        0x778ULL,
        0x4A8ULL,
        0x498ULL,
        0ULL,
        0x608ULL,

        0x1D60ULL,
        0x20ULL,
        0x10ULL,
        0x24C0ULL,
        0x80ULL,
        0ULL,

        0x8A0ULL,
        0x138ULL,
        0x101ULL,
        0x28ULL,
        0x81ULL,
        0x20ULL,
        0x30ULL
    };

    // Profile 2: Free Fire MAX India (com.garena.game.ffi) — verified from NINMODS_DUMP\dump.cs
    inline constexpr OffsetProfile kProfileFFMaxIndia {
        VARIANT_FFI,
        "FFI",
        "com.garena.game.ffi",

        0ULL,
        0ULL,
        // GameFacade$$CurrentMatch, GameFacade$$SetCurrentGame, GameFacade$$CurrentLocalPlayer
        { 0x71b8488ULL, 0x71b5940ULL, 0x71b8884ULL },
        0xB8ULL,

        0x90ULL,       // MatchGame.m_Match
        0xCCULL,       // JMAGGLCNGIG.LOEPAKMFNJO
        0xC0ULL,       // MatchGame.m_ReplicationEntitis
        0xD8ULL,       // JMAGGLCNGIG.MHJCLOPOBAA (localPlayer)
        0xD8ULL,       // MatchGame.m_CameraControllerManager

        0x614ULL,      // Player.<AKKPEKIHGAH>k__BackingField (AimRotation Quaternion)
        0x6A0ULL,      // Player.GBKFHDFCPMD (Head ITransformNode)
        0x6E8ULL,      // Player.GMJLIMFHMAE (LeftToe ITransformNode)
        0x690ULL,      // Player.AHNCPOJPPCL (FollowCamera)
        0x848ULL,      // Player.<AHDLLHMLNFI>k__BackingField (isFiring)
        0x70ULL,       // ReplicationEntity.m_PRIDataPool
        0x7CULL,       // AttackableEntity.CGJLEBOGBNP (isDead)
        0x770ULL,      // Player.GGJOLDEEIEN (AvatarManager)
        0x4A0ULL,      // Player.IsClientBot
        0x490ULL,      // Player.BDHGDLFDHAL (NickName)
        0x498ULL,      // Player.OriginalNickName fallback
        0x600ULL,      // Player.ActiveUISightingWeapon

        0ULL,          // 0x1D60 is a Single on FFI — do not read PhyXData
        0ULL,
        0ULL,
        0x24A8ULL,     // PlayerNetwork.m_ShadowState (FCIFKKJNAJF)
        0x80ULL,       // FCIFKKJNAJF.JDFKCAAFFKN (KOJPEFFGGIJ == 8 KnockDown)
        0x1258ULL,     // Player.IsKnockedDownBleed

        0x8A0ULL,      // HBIBDMMOOOK.JNGOKOIAFJN
        0x138ULL,      // AvatarManager.LHEDBMJJOLM
        0x101ULL,      // UmaAvatarSimple.IsVisible
        0x28ULL,       // UMAAvatarBase.umaData
        0x81ULL,       // UMAData.isTeammate
        0x30ULL,       // CameraControllerBase.AFMGCAELKBD
        0x20ULL        // CameraControllerBase.m_Manager / alt
    };

    inline const OffsetProfile* profile_for_variant(GameVariant v) {
        switch (v) {
            case VARIANT_FFMAX: return &kProfileFFMax;
            case VARIANT_FFI:   return &kProfileFFMaxIndia;
            default:            return nullptr;
        }
    }
}
