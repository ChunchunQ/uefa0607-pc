// UEFA Champions League 2006-2007: the game's own fixes to ReGPU's shaders and draws (uefa0607_shaders.cpp).
#pragma once
#include <cstdint>
#include <string>

uint32_t UclRewriteShader(uint64_t hash, std::string& hlsl, bool pixel); // Host::rewriteShader
bool UclNeuralAfterDraw(uint64_t vs, uint64_t ps);                      // Host::neuralAfterDraw
void UclOnSwap(uint64_t frame);                                         // from Host::onSwap
