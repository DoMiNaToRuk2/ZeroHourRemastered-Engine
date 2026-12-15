/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2026 0 Hour Remastered contributors
**
**	This program is free software: you can redistribute it and/or modify
**	it under the terms of the GNU General Public License as published by
**	the Free Software Foundation, either version 3 of the License, or
**	(at your option) any later version.
**
**	This program is distributed in the hope that it will be useful,
**	but WITHOUT ANY WARRANTY; without even the implied warranty of
**	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
**	GNU General Public License for more details.
**
**	You should have received a copy of the GNU General Public License
**	along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

// Zero Hour Remastered (new fire): reworked fire and explosion fireballs.
//
// DRAWING ONLY. The particle drawing code (W3DParticleSystemManager::doParticles) asks, for each fire / fireball particle
// system it is about to draw, for our own flipbook picture and for each particle's colour and flipbook moment. The particles
// themselves - where they are, how big, how long they live, how many - are the game's and are only read.
// Nothing the game logic reads is touched, no random numbers are drawn, nothing is saved.
// Switch: Options.ini RemasterNewFire = On / Off (Off when missing), -remasterNewFire on|off. Never runs in headless runs
// (nothing is drawn there). Implementation: W3DRemasterNewFire.cpp, sums: W3DRemasterNewFireMath.h.

#pragma once

#include "Lib/BaseType.h"

class ParticleSystem;
class TextureClass;
struct RGBColor;

/// Is the switch on? (read once, at the first drawn particle frame)
Bool RemasterNewFire_On();

/// While a map loads: makes the two fire pictures now (about 170 ms), so the first fire of the match does not freeze the
/// game for that long. Does nothing when new fire is off or the pictures exist already.
void RemasterNewFire_Prepare();

/// 0 = draw this system the classic way; otherwise which of our pictures it gets (remembered per system template).
Int RemasterNewFire_KindOf(ParticleSystem* sys);

/// Our picture for a kind (made in code the first time; not add-ref'd; null if it could not be made).
TextureClass* RemasterNewFire_Texture(Int kind);

/// 0 if the texture is not one of ours, else its kind.
Int RemasterNewFire_KindOfTexture(const TextureClass* texture);

/// One particle: from the game's colour, its total life and the life it has left (same unit), and its number, the colour to
/// draw (rgba: 4 floats; a = how much it covers) and the flipbook moment (0..15). turn = the particle's drawn turn (0..255 = a
/// full circle): a flame has an up, so its turn becomes a small lean; a fireball's is left alone.
void RemasterNewFire_Particle(Int kind, const RGBColor* color, UnsignedInt lifetime, UnsignedInt lifetimeLeft, UnsignedInt personality,
	Real* rgba, UnsignedByte* frame, UnsignedByte* turn);

/// Counted for the log line (particles drawn our way this frame).
void RemasterNewFire_NoteDrawn(Int kind, UnsignedInt particles);

/// TESTING AID (nothing without -remasterNewFireDemo on the command line): starts named particle systems of the game at a set
/// frame and place, so fires the test replays do not have (napalm, fire storm, SCUD, nuclear mushroom) can be pictured, with
/// the switch on or off. -remasterNewFireDemo <frame>@<x>@<y>@<System>+<System>[/<frame>@<x>@<y>@<System>...]
void RemasterNewFire_Demo();
