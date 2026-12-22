#include "Scene/CombatState.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cmath>

int main()
{
    CombatState state;
    assert(state.Health() == CombatState::MaxHealth);
    assert(!state.IsDead());

    state.TakeDamage(35);
    assert(state.Health() == 65);

    state.TakeDamage(65);
    assert(state.IsDead());
    assert(state.RespawnTimer() == CombatState::RespawnDelay);

    state.Update(1.0f);
    assert(std::abs(state.RespawnTimer() - 2.0f) < 0.001f);
    state.Update(2.0f);
    assert(state.IsRespawnReady());

    state.Reset();
    assert(state.Health() == CombatState::MaxHealth);
    assert(!state.IsDead());
}
