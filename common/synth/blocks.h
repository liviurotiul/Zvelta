#pragma once
// synth/blocks.h - all opt-in building blocks at once. They are separate from synth.h so that
// existing engines keep compiling the same code; include this (or one of the headers) to use them.
#include "synth/output_stage.h"  // SafetyLimiter, DcFilter
#include "synth/adaa.h"          // AdaaShaper<Shape>, AdaaTube, AdaaDrive<Shape>
#include "synth/smoothing.h"     // BlockSmoother
#include "synth/variation.h"     // VoiceVariation, ColorNoise
#include "synth/mod_delay.h"     // ModDelay
#include "synth/space.h"         // SpaceReverb (room / chamber / plate)
#include "synth/stereo.h"        // StereoWidener
#include "synth/meter.h"         // MeterTap (audio thread -> GUI)
