/*
**	0 Hour Remastered: turning tank road wheels - the draw helper (docs\plans\MODELS_AND_UPGRADES.md plan G).
**
**	One W3DRemasterRoadWheels per tank draw module (W3DTankDraw, and so W3DOverlordTankDraw; W3DTankTruckDraw). Every
**	drawn frame update() looks up the current render object in the table (W3DRemasterRoadWheels.h) once per model,
**	hangs that model's ZHR_RW wheel model on it and turns the wheel pivots by the distance the DRAWN unit moved and
**	turned. Client drawing only: reads the drawn matrix, the drawable's scale and Object::isEffectivelyDead (const);
**	nothing is saved or read by logic. The code is in W3DTankDraw.cpp (no build-file change needed).
*/

#pragma once

#include "Lib/BaseType.h"

class RenderObjClass;
class Drawable;
class Matrix3D;

class W3DRemasterRoadWheels
{
public:
	W3DRemasterRoadWheels()
		: m_Host(nullptr), m_Model(nullptr), m_Count(0), m_AddOn(nullptr),
			m_LastX(0.0f), m_LastY(0.0f), m_LastYaw(0.0f), m_LastValid(false)
	{
	}
	~W3DRemasterRoadWheels() { detach(); }

	/// every drawn frame, after W3DModelDraw::doDrawModule: robj = the draw module's current render object
	void update(RenderObjClass* robj, const Drawable* drawable, const Matrix3D* transformMtx);
	/// take the wheel model off (and drop our references)
	void detach();

private:
	W3DRemasterRoadWheels(const W3DRemasterRoadWheels&);
	W3DRemasterRoadWheels& operator=(const W3DRemasterRoadWheels&);

	enum { MAX_REMASTER_ROAD_WHEELS = 32 };
	RenderObjClass *m_Host;			///< the render object the wheel model was looked up for (own reference)
	RenderObjClass *m_Model;		///< the ZHR_RW model hung on m_Host (own reference), or nullptr
	Int m_Count;
	const char *m_AddOn;				///< add-on name of the last wheel model (a damaged hull with the same wheels keeps their angles)
	Int m_Bone[MAX_REMASTER_ROAD_WHEELS];		///< wheel pivot in m_Model
	Real m_Y[MAX_REMASTER_ROAD_WHEELS];			///< wheel centre's Y (left of the unit's centre line)
	Real m_Radius[MAX_REMASTER_ROAD_WHEELS];
	Real m_Angle[MAX_REMASTER_ROAD_WHEELS];
	Real m_LastX, m_LastY, m_LastYaw;				///< drawn position and heading at the last draw
	Bool m_LastValid;
};
