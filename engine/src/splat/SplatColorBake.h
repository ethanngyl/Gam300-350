/******************************************************************************
 * File:        SplatColorBake.h
 * Project:     Genesis
 * Author(s):	Ethan Ng Yong Le   (Primary, 100%)
 *
 * Description:
 * This file contains the declaration for BakeSplatColors, which gives the splats
 * a mesh export turns into ellipsoids the colour the Gaussian splat actually shows
 * at their position. A single splat's own colour is only one ingredient of the blend
 * the viewer draws (training only makes the blend match the photos), so solid
 * ellipsoids coloured by their own splat look blotchy next to the .ply.
 *
 * Copyright 2026 DigiPen Institute of Technology Singapore.
 * All rights reserved.
 ******************************************************************************/
#pragma once

#include "SplatData.h"

#include <vector>

//Renders scene (all splats, alpha-blended like the viewer, base colour only) from 48
//directions around it on the CPU, and sets each target's colour to the average rendered
//colour at its position over the views where it is on the visible surface, weighting
//views that face its flat side. reach[i] is target i's ellipsoid radius (how far from the
//rendered surface it may sit and still count as visible). Targets never visible (inside
//the model) keep their own colour. Safe to call from a worker thread; uses several threads.
void BakeSplatColors(const std::vector<SplatVertex>& scene, std::vector<SplatVertex>& targets,
                     const std::vector<float>& reach);
