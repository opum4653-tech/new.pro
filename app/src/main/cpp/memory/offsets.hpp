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
        uintptr_t   playerAimInfo;
        uintptr_t   aimInfoDirection;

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
        /* .variant             = */ VARIANT_FFMAX,
        /* .tag                 = */ "FFMAX",
        /* .packageName         = */ "com.dts.freefiremax",

        /* .gameFacade          = */ 0xAACF380,
        /* .gameFacadeAlt       = */ 0xAACF380,
        /* .facadeMethodRvas    = */ { 0, 0, 0 },
        /* .gameFacadeP2        = */ 0xB8,

        /* .baseGameMatch       = */ 0x90,
        /* .matchIsRunning      = */ 0xCC,
        /* .matchPlayerDict     = */ 0xC8,
        /* .matchLocalPlayer    = */ 0xD8,
        /* .cameraBase          = */ 0xD8,

        /* .playerRotation      = */ 0x694,
        /* .playerHeadTF        = */ 0x728,
        /* .playerFootTF        = */ 0x750,
        /* .playerCamera        = */ 0x718,
        /* .playerIsFiring      = */ 0x8D0,
        /* .playerHP            = */ 0x70,
        /* .playerIsDead        = */ 0x7C,
        /* .playerAvatar        = */ 0x7F8,
        /* .playerIsBot         = */ 0x520,
        /* .playerName          = */ 0x510,
        /* .playerNameAlt       = */ 0,
        /* .playerWeapon        = */ 0x608,
        /* .playerAimInfo       = */ 0xF28,
        /* .aimInfoDirection    = */ 0x40,

        /* .playerPhyXData      = */ 0x1D60,
        /* .playerPhyXMaybeDead = */ 0x20,
        /* .playerPhyXIsKnocked = */ 0x10,
        /* .playerShadowState   = */ 0x24C0,
        /* .playerShadowXPose   = */ 0x80,
        /* .playerKnockedBleed  = */ 0,

        /* .weaponIsSight       = */ 0x8A0,
        /* .avatarUma           = */ 0x138,
        /* .umaVisible          = */ 0x109,
        /* .umaData             = */ 0x28,
        /* .umaDataTeammate     = */ 0x81,
        /* .cameraFollow        = */ 0x30,
        /* .cameraFollowAlt     = */ 0x20
    };

    // Profile 2: Free Fire MAX India (com.garena.game.ffi) — verified from NINMODS_DUMP\dump.cs
    inline constexpr OffsetProfile kProfileFFMaxIndia {
        /* .variant             = */ VARIANT_FFI,
        /* .tag                 = */ "FFI",
        /* .packageName         = */ "com.garena.game.ffi",

        /* .gameFacade          = */ 0,
        /* .gameFacadeAlt       = */ 0,
        /* .facadeMethodRvas    = */ { 0x71b8488, 0x71b5940, 0x71b8884 }, // CurrentMatch, SetCurrentGame, CurrentLocalPlayer
        /* .gameFacadeP2        = */ 0xB8,

        /* .baseGameMatch       = */ 0x90,       // MatchGame.m_Match
        /* .matchIsRunning      = */ 0xCC,       // JMAGGLCNGIG.LOEPAKMFNJO
        /* .matchPlayerDict     = */ 0xC0,       // MatchGame.m_ReplicationEntitis
        /* .matchLocalPlayer    = */ 0xD8,       // JMAGGLCNGIG.MHJCLOPOBAA (localPlayer)
        /* .cameraBase          = */ 0xD8,       // MatchGame.m_CameraControllerManager

        /* .playerRotation      = */ 0x614,      // Player.<AKKPEKIHGAH>k__BackingField (AimRotation Quaternion)
        /* .playerHeadTF        = */ 0x6A0,      // Player.GBKFHDFCPMD (Head ITransformNode)
        /* .playerFootTF        = */ 0x6E8,      // Player.GMJLIMFHMAE (LeftToe ITransformNode)
        /* .playerCamera        = */ 0x690,      // Player.AHNCPOJPPCL (FollowCamera)
        /* .playerIsFiring      = */ 0x848,      // Player.<AHDLLHMLNFI>k__BackingField (isFiring)
        /* .playerHP            = */ 0x70,       // ReplicationEntity.m_PRIDataPool
        /* .playerIsDead        = */ 0x7C,       // AttackableEntity.CGJLEBOGBNP (isDead)
        /* .playerAvatar        = */ 0x770,      // Player.GGJOLDEEIEN (AvatarManager)
        /* .playerIsBot         = */ 0x4A0,      // Player.IsClientBot
        /* .playerName          = */ 0x490,      // Player.BDHGDLFDHAL (NickName)
        /* .playerNameAlt       = */ 0x498,      // Player.OriginalNickName fallback
        /* .playerWeapon        = */ 0x600,      // Player.ActiveUISightingWeapon
        /* .playerAimInfo       = */ 0,
        /* .aimInfoDirection    = */ 0,

        /* .playerPhyXData      = */ 0,          // 0x1D60 is a Single on FFI — do not read PhyXData
        /* .playerPhyXMaybeDead = */ 0,
        /* .playerPhyXIsKnocked = */ 0,
        /* .playerShadowState   = */ 0x24A8,     // PlayerNetwork.m_ShadowState (FCIFKKJNAJF)
        /* .playerShadowXPose   = */ 0x80,       // FCIFKKJNAJF.JDFKCAAFFKN (KOJPEFFGGIJ == 8 KnockDown)
        /* .playerKnockedBleed  = */ 0x1258,     // Player.IsKnockedDownBleed

        /* .weaponIsSight       = */ 0x8A0,      // HBIBDMMOOOK.JNGOKOIAFJN
        /* .avatarUma           = */ 0x138,      // AvatarManager.LHEDBMJJOLM
        /* .umaVisible          = */ 0x101,      // UmaAvatarSimple.IsVisible
        /* .umaData             = */ 0x28,       // UMAAvatarBase.umaData
        /* .umaDataTeammate     = */ 0x81,       // UMAData.isTeammate
        /* .cameraFollow        = */ 0x30,       // CameraControllerBase.AFMGCAELKBD
        /* .cameraFollowAlt     = */ 0x20        // CameraControllerBase.m_Manager / alt
    };

    inline const OffsetProfile* profile_for_variant(GameVariant v) {
        switch (v) {
            case VARIANT_FFMAX: return &kProfileFFMax;
            case VARIANT_FFI:   return &kProfileFFMaxIndia;
            default:            return nullptr;
        }
    }
}
