// dice.h
#ifndef DICE_H
#define DICE_H

#include <stdint.h>

typedef struct {
    uint8_t d1, d2;
    float probability;  // 1/36 for doubles, 2/36 for non-doubles
} DiceRoll;

// All 21 unique dice outcomes
static const DiceRoll DICE_ROLLS[21] = {
    {1, 1, 1.0f/36}, {2, 2, 1.0f/36}, {3, 3, 1.0f/36},
    {4, 4, 1.0f/36}, {5, 5, 1.0f/36}, {6, 6, 1.0f/36},
    {1, 2, 2.0f/36}, {1, 3, 2.0f/36}, {1, 4, 2.0f/36},
    {1, 5, 2.0f/36}, {1, 6, 2.0f/36}, {2, 3, 2.0f/36},
    {2, 4, 2.0f/36}, {2, 5, 2.0f/36}, {2, 6, 2.0f/36},
    {3, 4, 2.0f/36}, {3, 5, 2.0f/36}, {3, 6, 2.0f/36},
    {4, 5, 2.0f/36}, {4, 6, 2.0f/36}, {5, 6, 2.0f/36}
};

#define NUM_DICE_ROLLS 21

#endif
