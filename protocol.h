#pragma once
#include <cstdint>
#define ORH_SOCKET "/run/obs-raw-hotkeys/sock"
enum : uint32_t { ORH_SHIFT = 1, ORH_CTRL = 2, ORH_ALT = 4, ORH_SUPER = 8 };
// plugin -> serviço: vetor de OrhCombo (o primeiro é um cabeçalho zerado)
struct OrhCombo {
	uint32_t mods, sym, button;
};
constexpr int ORH_MAX = 512;

// serviço -> plugin
struct OrhEvent {
	uint32_t down, code, mods, sym; // code: tecla física; sym: keysym XKB (0 = nenhum)
};
