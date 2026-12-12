/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2025 Electronic Arts Inc.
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

////////////////////////////////////////////////////////////////////////////////
//																																						//
//  (c) 2001-2003 Electronic Arts Inc.																				//
//																																						//
////////////////////////////////////////////////////////////////////////////////

// W3DDynamicLight.h
// Class to generate texture for terrain.
// Author: John Ahlquist, April 2001

#pragma once

#include "WW3D2/light.h"
#include "Lib/BaseType.h"
class HeightMapRenderObjClass;

/*************************************************************************
**                             W3DDynamicLight
***************************************************************************/
class W3DDynamicLight : public LightClass
{
friend class BaseHeightMapRenderObjClass;
friend class HeightMapRenderObjClass;
protected:
	/// Values used by HeightMapRenderObjClass to update the height map.
	Bool		m_priorEnable;
	Bool		m_processMe;


	Int			m_prevMinX, m_prevMinY, m_prevMaxX, m_prevMaxY;
	Int			m_minX, m_minY, m_maxX, m_maxY;

	Bool		m_enabled;

	Bool		m_decayRange;
	Bool		m_decayColor;
	UnsignedInt m_curDecayFrameCount;
	UnsignedInt m_curIncreaseFrameCount;
	UnsignedInt m_decayFrameCount;
	UnsignedInt m_increaseFrameCount;
	Real		m_targetRange;
	Vector3 m_targetAmbient;
	Vector3 m_targetDiffuse;
	UnsignedInt m_fadeLogicFrame;	///< 0 Hour Remastered (fx track): the logic frame of the last fade step (RemasterSteadyLightPulses)

	void stepFade();	///< 0 Hour Remastered (fx track): one step of the grow/fade (the classic On_Frame_Update body)


public:
	W3DDynamicLight();
	virtual ~W3DDynamicLight() override;

public:
	virtual void					On_Frame_Update() override;

	void setEnabled(Bool enabled) { m_enabled = enabled; m_decayRange = false; m_decayFrameCount = 0; m_decayColor = false; m_increaseFrameCount = 0;};
	Bool isEnabled() {return m_enabled;};


	/// 0 frameIncreaseTime means it starts out full size/intensity, 0 decay time means it lasts forever.
	void setFrameFade(UnsignedInt frameIncreaseTime, UnsignedInt decayFrameTime);
	void setDecayRange() {m_decayRange = true;};
	void setDecayColor() {m_decayColor = true;};
	// Cull returns true if the terrain vertex at x,y is outside of the light's influence.
	Bool cull(Int x, Int y ) {return (x<m_minX||y<m_minY||x>m_maxX||y>m_maxY);}
};

// 0 Hour Remastered (glowfix, drawing only): a soft round edge for the light pulses' glow on the ground. Classic: full light
// inside the inner range, a straight fade to nothing at the outer range - and while a pulse decays its outer range shrinks down
// to the inner range, so for most of its life the glow was a hard-edged disc, drawn on the 10-unit terrain grid as a blocky
// patch with straight edges (the yellow ground glow under a Nuke Cannon blast). Now the fade always spans at least the outer
// 45 % of the outer range and follows a smooth curve; the outer range (how far the light reaches) is unchanged.
inline Real W3DDynamicLight_SoftInner(Real inner, Real outer)
{
	const Real cap = outer * 0.55f;
	return inner < cap ? inner : cap;
}
inline Real W3DDynamicLight_SoftFalloff(Real dist, Real inner, Real outer)
{
	if (!(dist < outer))
		return 0.0f;
	const Real start = W3DDynamicLight_SoftInner(inner, outer);
	if (dist <= start)
		return 1.0f;
	const Real x = (outer - dist) / (outer - start);
	return x * x * (3.0f - 2.0f * x);
}
