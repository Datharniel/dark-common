#pragma once

#include "dark/pedals/Pedal.h"

#include <memory>

/** Factories for every pedal. The parameter order of each is in engine/PedalCatalog.cpp. */
namespace dark::pedals
{

// Dynamics.cpp
std::unique_ptr<Pedal> makeCompressor();
std::unique_ptr<Pedal> makeBoost();
std::unique_ptr<Pedal> makeGate();
std::unique_ptr<Pedal> makeVolume();
std::unique_ptr<Pedal> makeGraphicEq();

// Drive.cpp
std::unique_ptr<Pedal> makeOverdrive();
std::unique_ptr<Pedal> makeDistortion();
std::unique_ptr<Pedal> makeFuzz();
std::unique_ptr<Pedal> makeWah();

// Modulation.cpp
std::unique_ptr<Pedal> makeChorus();
std::unique_ptr<Pedal> makePhaser();
std::unique_ptr<Pedal> makeFlanger();
std::unique_ptr<Pedal> makeTremolo();
std::unique_ptr<Pedal> makeVibrato();

// Delays.cpp
std::unique_ptr<Pedal> makeDigitalDelay();
std::unique_ptr<Pedal> makeTapeDelay();

// Reverb.cpp
std::unique_ptr<Pedal> makeReverb();

// Pitch.cpp (milestone 7)
std::unique_ptr<Pedal> makeOctaver();
std::unique_ptr<Pedal> makePitchShifter();

// Looper.cpp (milestone 10)
std::unique_ptr<Pedal> makeLooper();

// Milestone 14
std::unique_ptr<Pedal> makeTransparentDrive(); // Drive.cpp
std::unique_ptr<Pedal> makeAnalogDelay();      // Delays.cpp
std::unique_ptr<Pedal> makeEnvelopeFilter();   // EnvelopeFilters.cpp
std::unique_ptr<Pedal> makeOptoFilter();       // EnvelopeFilters.cpp
std::unique_ptr<Pedal> makeAttackDecay();      // AttackDecay.cpp

// Keys.cpp: keyboard pedals (Dark Purr)
std::unique_ptr<Pedal> makeRotary();
std::unique_ptr<Pedal> makeKeysEq();
std::unique_ptr<Pedal> makeAutoPan();

} // namespace dark::pedals
