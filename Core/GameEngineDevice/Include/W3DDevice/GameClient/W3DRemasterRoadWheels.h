/*
**	0 Hour Remastered: turning tank road wheels (docs\plans\MODELS_AND_UPGRADES.md plan G / section 5 item 5).
**
**	EA's tanks have their road wheels painted into the hull and tread meshes, with no wheel bones, and we may not add
**	bones to EA's models. So each tank gets ONE new draw-only model of its own, ZHR_RW<abbr>, whose own small skeleton
**	holds the wheels: pivot 0 = root, then one pivot per wheel at the wheel centre named WL01.. (left side, model +Y)
**	or WR01.. (right side, model -Y), each with its wheel mesh round about the pivot's local Y axis. W3DTankDraw hangs
**	that model on the tank's bone `bone` ("" = the tank's root) and turns each wheel pivot (Capture_Bone /
**	Control_Bone on OUR model only, like W3DTruckDraw turns truck tyres) by the distance the drawn tank moved.
**
**	Which tanks: every mounted art\w3d\zhr_rw*.w3d model names them itself with extra (mesh-less) pivots "T:<tank model>",
**	e.g. T:AVLEOPARD and T:AVLEOPARD_D, and optionally "B:<bone>" for the tank bone to hang on (none = the tank's root).
**	The wheel radius is each wheel mesh's own half height. The table below is only a fallback.
**
**	Read only by the client draw code (never by logic, never an INI, nothing saved). The art is made by our own scripts
**	(tools\w3d) and mounted from GameData\RemasterModels\*.hdbig (art\w3d\zhr_*.w3d only) when RemasterRoadWheels = On.
**	Names: ZHR_ prefix, under 16 characters, so they can never match a bone or part name the INIs or the draw code
**	look for (TREADS, FIRE, MUZZLE, TURRET, ...).
*/

#pragma once

struct W3DRemasterRoadWheelSet
{
	const char* model;		///< W3D model name of a condition state (case-insensitive), e.g. AVLeopard or its damaged AVLeopard_D
	const char* addOn;		///< the road-wheel model = file art\w3d\<addOn>.w3d (hierarchy + HLOD of the same name)
	const char* bone;			///< existing bone of `model` the wheel model hangs on; "" = the model's root
	float radius;					///< wheel radius in model units; 0 = each wheel's own mesh (half its height)
};

// Normally EMPTY: each wheel model names its own tanks (see below), so new art needs no code change. A row here is only a
// fallback / override for a wheel model that does not carry its own "T:" pivots. The last row (nullptr) ends the table.
static const W3DRemasterRoadWheelSet s_remasterRoadWheels[] =
{
	{ nullptr, nullptr, nullptr, 0.0f }
};

static const int s_remasterRoadWheelCount = sizeof(s_remasterRoadWheels) / sizeof(s_remasterRoadWheels[0]);

/// Which side a wheel pivot is on, from its name: WL.. = left (+1), WR.. = right (-1), anything else = does not turn (0).
inline int remasterRoadWheelSide(const char* boneName)
{
	if (boneName == nullptr)
		return 0;
	// the HLOD may hand back "MODEL.WL01"; look at the part after the dot
	const char* dot = boneName;
	for (const char* p = boneName; *p; ++p)
		if (*p == '.')
			dot = p + 1;
	if ((dot[0] == 'W' || dot[0] == 'w') && (dot[1] == 'L' || dot[1] == 'l'))
		return 1;
	if ((dot[0] == 'W' || dot[0] == 'w') && (dot[1] == 'R' || dot[1] == 'r'))
		return -1;
	return 0;
}

/// How far (in radians, about the wheel's +Y axle) a wheel turns when the drawn tank moves `forward` units along its own
/// X axis and turns `yawDelta` radians (counter-clockwise seen from above = positive), for a wheel `wheelY` units left of
/// the turning centre with radius `radius`. A point on a wheel at +Y moves back by yawDelta * wheelY when turning left,
/// so the two sides counter-rotate when the tank pivots in place. Positive = the top of the wheel moves forward
/// (Matrix3D::Rotate_Y(+a) takes local +Z towards +X).
inline float remasterRoadWheelRoll(float forward, float yawDelta, float wheelY, float radius)
{
	if (radius <= 0.001f)
		return 0.0f;
	return (forward - yawDelta * wheelY) / radius;
}
