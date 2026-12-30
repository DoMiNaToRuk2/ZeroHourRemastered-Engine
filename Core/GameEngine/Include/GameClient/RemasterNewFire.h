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
#include <list>

class Particle;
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

/// The flamethrower (Dragon Tank stream, its hit, drops and fire wall; also with black napalm): which part of it this system is
/// (0 = none; ZHRJet::Role in W3DRemasterFlameJetMath.h). Only while its picture exists.
Int RemasterNewFire_FlameRole(ParticleSystem* sys);

/// Once per drawn frame, before the particle systems: the camera (world-space right and up, its place), and whether soft particles are on.
void RemasterNewFire_FlameBegin(const Real* right, const Real* up, const Real* eye, Bool softParticles);

/// A stream system (any role) is about to be looked at: remembers the shot it hangs on. Reads only. Returns true if the drawing
/// makes this system's fire itself (RemasterNewFire_FlameJets), so its own particles are not drawn.
Bool RemasterNewFire_FlameNote(ParticleSystem* sys, Int role);

/// One particle of a flamethrower system: changes the drawn place, size, colour, picture cell, turn; axis = how it is stretched.
/// Returns false if it is not drawn.
Bool RemasterNewFire_FlameParticle(Int kind, Int role, Particle* p, Real* pos, Real* size, Real* rgba, UnsignedByte* frame, UnsignedByte* turn, Real* axis);

/// The jets themselves (and the smoke over their hits) of one picture kind: puffs from number "first" on, at most "room".
/// Returns how many were written; fewer than room = that was all. laid = those laid on the ground
/// around soldiers (asked for first), plane = the ground there (PointGroupClass::Set_Point_Planes). box = the visible box (centre, half size).
Int RemasterNewFire_FlameJets(Int kind, Bool laid, Int first, Int room, const Real* boxCentre, const Real* boxExtent,
	Real* pos, Real* size, Real* rgba, UnsignedByte* frame, UnsignedByte* turn, Real* axis, Real* plane);

/// The lit ground at the feet of the fire walls drawn this frame: soft round patches lying flat (at most "room"), one plain
/// picture, adding light. Writes how many; returns the picture (null = none).
TextureClass* RemasterNewFire_FlameGround(Int room, Real* pos, Real* size, Real* rgba, UnsignedByte* turn, Int* count);

/// Is this part of the flamethrower the fire on the ground (it stands on the ground and must not fade against it)?
Bool RemasterNewFire_FlameOnGround(Int role);

/// First picture kind of the flamethrower (kinds from here on have 8 x 8 cells and stretched points), and one past the last.
enum { REMASTER_FLAME_KIND_FIRST = 3, REMASTER_FLAME_KIND_END = 6 };

/// Is the thin line of a projectile stream with this picture, through these points (x y z each), replaced by our jet?
Bool RemasterNewFire_ReplacesStream(const char* textureName, const Real* points, Int count);

/// 0 Hour Remastered (fire art, W3DRemasterFireArtMath.h): an effect list was shown at this place (told by the FXList hook): the
/// Aurora's bomb and the SCUD Storm's warheads are drawn our way from here on. Drawing only.
enum RemasterBlastArt { REMASTER_BLAST_AURORA = 1, REMASTER_BLAST_SCUDSTORM = 2 };
void RemasterNewFire_Blast(RemasterBlastArt art, const Coord3D* pos);

/// The colour a light pulse of an effect is shown with: where black napalm burns the pulses of one moment share their light (its colour stays). Drawing only.
RGBColor RemasterNewFire_PulseColour(const Coord3D* pos, const RGBColor* color);

/// Is this system one of the classic parts of an Aurora bomb that is drawn our way (not drawn then)? Told by the place and frame of
/// the effect list and by descent from it, so the A-10's and other bombs' same systems stay.
Bool RemasterNewFire_StrikeOwns(ParticleSystem* sys);

/// Notes the parts of the blasts above and the light limit of stacked SCUD fire, flares and toxin puddles: once a frame the game's systems are looked through (reads only).
void RemasterNewFire_ShareBegin(const std::list<ParticleSystem*>& systems, Real centreX, Real centreY, Real extentX, Real extentY);	///< (the view's box)
/// Which limit this system's particles have (0 = none), and what one of them is drawn with.
Int RemasterNewFire_ShareOf(ParticleSystem* sys);
void RemasterNewFire_Share(Int share, Particle* p, Real* rgba, Real* size);

/// Counted for the log line (particles drawn our way this frame).
void RemasterNewFire_NoteDrawn(Int kind, UnsignedInt particles);

/// TESTING AID (nothing without -remasterNewFireDemo on the command line): starts named particle systems of the game at a set
/// frame and place, so fires the test replays do not have (napalm, fire storm, SCUD, nuclear mushroom) can be pictured, with
/// the switch on or off. -remasterNewFireDemo <frame>@<x>@<y>@<System>+<System>[/<frame>@<x>@<y>@<System>...]
void RemasterNewFire_Demo();
