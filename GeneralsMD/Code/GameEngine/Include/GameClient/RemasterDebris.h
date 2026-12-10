/*
**	0 Hour Remastered: building break-up (RemasterBuildingDebris). Client-only drawing hook.
**
**	Drawable::reactToBodyDamageStateChange tells this hook when a building's drawable turns to rubble (the moment the
**	player sees it die). The W3D device code (W3DRemasterDebris.cpp) throws client-only chunk models from it. Nothing
**	here is read by the game logic, nothing is saved, no logic random numbers, no logic objects.
*/

#pragma once

class Drawable;

class RemasterDebrisInterface
{
public:
	virtual ~RemasterDebrisInterface() {}
	virtual void onBuildingDestroyed(Drawable* draw) = 0;	///< the drawable just switched to rubble (not during map load)
	virtual void onBuildingBadlyDamaged(Drawable* draw) { (void)draw; }	///< just switched to really damaged (a few pieces fall off)
	virtual void onBuildingDamaged(Drawable* draw) { (void)draw; }	///< just switched from pristine to damaged (1-2 bits fall off)
};

extern RemasterDebrisInterface* TheRemasterDebris;	///< nullptr when the switch is off (defined in Drawable.cpp)
