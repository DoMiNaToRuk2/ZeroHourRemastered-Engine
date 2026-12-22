#pragma once
// Zero Hour Remastered: the free-flying camera of the "Shellmap Fly Around" map (RemasterMapPack.h). CLIENT ONLY: it exists
// in a single player game on that map and nowhere else, so it is no help against anybody. Drawing camera only.
//   W A S D  fly      Q / E  down / up      hold the right mouse button and move, or the arrow keys  look around
//   Shift faster, Ctrl slower, mouse wheel = speed      F  the normal camera and back      H  hide the interface

class GameMessageTranslator;

namespace RemasterFlyCamera
{
	GameMessageTranslator* createTranslator();
	/// One step per drawn picture. TRUE = the fly camera draws this picture; eye, yaw and pitch (radians) are where it is.
	Bool update(Coord3D& eye, Real& yaw, Real& pitch);
	/// TRUE while the fly camera draws.
	Bool isOn();
}
