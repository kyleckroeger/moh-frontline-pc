// settings: config/GMFE69/GameMessage.json
// replaces: Get_currentMission__10CShellMenuFv
// replaces: Get_currentStage__10CShellMenuFv
//
// Test harness, not game code: a decomp probe (research/probes there; tools/route_bot.py links it with
// add_probes.py --define CARRY_MISSION=M --define CARRY_STAGE=S). As the decomp's level_1_3_carry.cpp for any level
// M_S with S > 1: start a new game in level M_S, the shell recording M_(S-1) as finished successfully with full
// health and 20 rounds for every weapon slot, as SetFinishedLevelData does at the end of a won level, so the player
// comes with health and ammunition as in the campaign (CShellMenu::ShouldIUsePlayersFinishedLevelData(M, S)).
// The port does the same for --route-level M_S_carry (pc/patches/src/game/ShellMenu.cpp.patch).
// Offsets: m_finished[6][4] at 0x258, 0xbc bytes each: health (float), ammo[45], successful at +0xb8.
struct FinishedLevel {
    float health;
    unsigned int ammo[45];
    bool successful;
    unsigned char pad[3];
};

class CShellMenu {
public:
    unsigned int Get_currentMission();
    unsigned int Get_currentStage();
    void Carry();
    int unknown00;
    unsigned int m_mission;
    unsigned int m_stage;
    unsigned char unknown0c[0x258 - 0xc];
    FinishedLevel m_finished[6][4];
};

void CShellMenu::Carry() {
    m_mission = CARRY_MISSION;
    m_stage = CARRY_STAGE;
    FinishedLevel& f = m_finished[CARRY_MISSION - 1][CARRY_STAGE - 2];
    f.health = 100.0f;
    for (int i = 0; i < 45; i++)
        f.ammo[i] = 20;
    f.successful = true;
}

unsigned int CShellMenu::Get_currentMission() {
    Carry();
    return m_mission;
}

unsigned int CShellMenu::Get_currentStage() {
    Carry();
    return m_stage;
}
