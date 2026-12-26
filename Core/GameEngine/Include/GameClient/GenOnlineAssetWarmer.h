#pragma once

#include "Common/AsciiString.h"

#include <vector>

class ThingTemplate;

/// Loads the models, textures and command bar pictures of things before their first object appears, so the first one does
/// not stall a frame. A worker thread reads the files from disk, so the main thread finds them in the memory of Windows. The
/// main thread then makes one texture at a time and parses the models, outside the logic update and within a time budget.
/// Something needed earlier is loaded on the spot, as without the warmer.
/// It changes no game state, because a model loads the same whenever it loads.
namespace GenOnlineAssetWarmer
{
	/// A file, or the part of an archive that holds one. Size 0 = the whole file.
	struct DiskFile
	{
		AsciiString path;
		UnsignedInt offset;
		UnsignedInt size;
	};

	/// A texture used by a model: its name and the piece of the model file that describes it.
	struct ModelTexture
	{
		AsciiString name;
		std::vector<char> description;
	};

	/// How the display device finds and loads things.
	struct Device
	{
		/// Lists the models and animations a thing can show on this map and the W3D files they live in, with or without the damaged ones.
		void (*collect)(const ThingTemplate* thingTemplate, Bool withDamaged, std::vector<AsciiString>& models, std::vector<AsciiString>& animations, std::vector<AsciiString>& files);
		/// Loads one model or animation unless the asset manager holds it already.
		void (*load)(const AsciiString& name, Bool animation);
		/// Lists the textures named in the content of a W3D file.
		void (*listTextures)(const std::vector<char>& w3dFile, std::vector<ModelTexture>& textures);
		/// Finds the files a texture is made from (its picture, normal map and roughness map). FALSE = it is loaded already.
		Bool (*findTextureFiles)(const AsciiString& name, std::vector<DiskFile>& files);
		/// Loads a texture exactly as the model that uses it does.
		void (*loadTexture)(const ModelTexture& texture);
		/// Loads a page of command bar pictures, or the picture of a particle.
		void (*loadPicture)(const AsciiString& name, Bool commandBar);
		/// Makes the grass and the pictures that are painted in code (called during the loading screen).
		void (*prepareEffects)();
	};

	/// The display device registers how it finds and loads the assets of a thing.
	void setDevice(const Device& device);

	/// Forgets everything of the last match. Call before its things are deleted.
	void reset();

	/// Ends the reading threads. Call once when the game quits, while the memory manager still works.
	void shutdown();

	/// Clears the queues of the last match, lists the buildable things of the sides in play for loading in the background
	/// and loads the undamaged structures right away within a time budget.
	void startGame();

	/// Puts a thing that is about to appear ahead of the background list.
	void request(const ThingTemplate* thingTemplate);

	/// Reads loose files in the background. TRUE = they are read, or nothing is read ahead now.
	Bool readAhead(const std::vector<AsciiString>& files);

	/// Loads what is read so far within a small time budget and keeps the reading thread busy with the next things.
	void update();
}
