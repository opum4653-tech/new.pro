#pragma once
// ============================================================================
// FREE FIRE MAX (ARM64) VERIFIED OFFSETS (SYNCED FROM crack_master)
// ============================================================================
#include <cstdint>

namespace Offsets {
    namespace Base {
        constexpr uintptr_t GameFacade        = 0xAD68E18;
        constexpr uintptr_t GameFacade_Alt    = 0xAD6DC18;
        constexpr uintptr_t GameFacade_P2     = 0xB8;
        constexpr uintptr_t BaseGame_Match    = 0x90;
        constexpr uintptr_t MatchIsRunning    = 0xCC;
        constexpr uintptr_t Match_PlayerDict  = 0xC0;
        constexpr uintptr_t Match_LocalPlayer = 0xD8;
    }

    namespace Dict {
        constexpr uintptr_t Entries     = 0x18;
        constexpr uintptr_t Count       = 0x20;
        constexpr uintptr_t ArrayHeader = 0x20;
        constexpr uintptr_t EntryStride = 0x18;
    }

    namespace Player {
        constexpr uintptr_t Rotation       = 0x61C;
        constexpr uintptr_t HeadTF         = 0x6A8;
        constexpr uintptr_t FootTF         = 0x6F0;
        constexpr uintptr_t Camera         = 0x698;
        constexpr uintptr_t IsFiring       = 0x850;
        constexpr uintptr_t HP             = 0x70;
        constexpr uintptr_t IsDead         = 0x7C;
        constexpr uintptr_t Avatar         = 0x778;
        constexpr uintptr_t IsBot          = 0x4A8;
        constexpr uintptr_t Name           = 0x498;
        constexpr uintptr_t Weapon         = 0x608;
        constexpr uintptr_t PhyXData       = 0x1D60;
        constexpr uintptr_t PhyX_MaybeDead = 0x20;
        constexpr uintptr_t PhyX_IsKnocked = 0x10;
    }

    namespace Weapon {
        constexpr uintptr_t IsSight = 0x8A0;
    }

    namespace Avatar {
        constexpr uintptr_t Uma              = 0x138;
        constexpr uintptr_t Uma_Visible      = 0x101;
        constexpr uintptr_t Uma_Data         = 0x28;
        constexpr uintptr_t UmaData_Teammate = 0x81;
    }

    namespace Camera {
        constexpr uintptr_t Follow     = 0x20;
        constexpr uintptr_t Follow_Alt = 0x30;
        constexpr uintptr_t IntPtr     = 0x10;
        constexpr uintptr_t Matrix     = 0x100;
    }

    namespace HP {
        constexpr uintptr_t List  = 0x10;
        constexpr uintptr_t Entry = 0x20;
        constexpr uintptr_t Value = 0x18;
    }
}
