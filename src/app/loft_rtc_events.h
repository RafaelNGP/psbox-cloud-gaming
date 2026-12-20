// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "util/json.h"
#include <algorithm>
#include <cstdint>
#include <string>

namespace xc::app::loft_rtc {

enum class Failure { Timeout, Unavailable, Limited, Negotiation, Signaling, Interrupted, Expired };

inline Failure signalingFailure(int status, bool joining) {
    if (status == 429) return Failure::Limited;
    if (status == 408 || status == 504) return Failure::Timeout;
    if (status == 404 || (joining && (status == 403 || status == 409))) return Failure::Unavailable;
    return Failure::Signaling;
}

inline const char* failureText(Failure error) {
    switch (error) {
        case Failure::Timeout: return "A conexão com o Loft expirou.";
        case Failure::Unavailable: return "Sala indisponível. Confira o código e o PIN.";
        case Failure::Limited: return "Muitas tentativas. Aguarde antes de tentar novamente.";
        case Failure::Negotiation: return "Não foi possível estabelecer uma conexão direta.";
        case Failure::Interrupted: return "A conexão com o Loft foi interrompida.";
        case Failure::Expired: return "A sala expirou. Crie outra para receber visitas.";
        default: return "Serviço de salas indisponível. Tente novamente.";
    }
}

// The server issues a random per-attempt handle. Never copy signaling payloads,
// player identities, room codes or network diagnostics into the analytics queue.
inline json::Value event(const std::string& attempt, const std::string& kind, uint64_t elapsed) {
    auto payload = json::Value::object();
    payload.set("action","event");
    payload.set("attempt",attempt);
    payload.set("event",kind);
    if (kind == "connected") payload.set("elapsedMs",int(std::min<uint64_t>(elapsed,120000)));
    return payload;
}

} // namespace xc::app::loft_rtc
