#pragma once

class GJBaseGameLayer;

namespace skkbot2 {
void entryFreezeReset();
bool isEntryFrozen();
double getExtraDelta();
}

void resetSimulationTimingState();
void disableExpectedTicksPatch();
void dropCarry();
