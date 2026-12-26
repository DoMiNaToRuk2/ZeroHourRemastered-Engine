#include "W3DDevice/GameClient/GenOnlineW3DAssetFiles.h"

#include "Common/ArchiveFileSystem.h"
#include "Common/FileSystem.h"
#include "Common/GlobalData.h"
#include "Common/LocalFileSystem.h"
#include "Common/Registry.h"
#include "Common/ThingTemplate.h"
#include "GameClient/GenOnlineAssetWarmer.h"
#include "W3DDevice/GameClient/Module/W3DModelDraw.h"
#include "W3DDevice/GameClient/W3DAssetManager.h"
#include "W3DDevice/GameClient/W3DDisplay.h"
#include "W3DDevice/GameClient/W3DRemasterGrass.h"
#include "W3DDevice/GameClient/W3DRemasterRenderTools.h"
#include "WW3D2/hanim.h"
#include "WW3D2/render2d.h"
#include "WW3D2/texture.h"
#include "WW3D2/textureloader.h"
#include "WW3D2/w3d_file.h"
#include "WWLib/chunkio.h"
#include "WWLib/ramfile.h"

#include <algorithm>
#include <cstring>

namespace
{

void addOnce(std::vector<AsciiString>& names, const AsciiString& name)
{
	for (std::vector<AsciiString>::const_iterator it = names.begin(); it != names.end(); ++it)
	{
		if (it->compareNoCase(name) == 0)
		{
			return;
		}
	}
	names.push_back(name);
}

// Every set of conditions this state is for asks for one of these flags.
Bool isOnlyFor(const ModelConditionInfo& state, ModelConditionFlagType a, ModelConditionFlagType b, ModelConditionFlagType c)
{
	const std::vector<ModelConditionFlags>& sets = state.m_conditionsYesVec;
	return !sets.empty() && std::all_of(sets.begin(), sets.end(), [=](const ModelConditionFlags& set) { return set.test(a) || set.test(b) || set.test(c); });
}

void collectW3DAssetFiles(const ThingTemplate* thingTemplate, Bool withDamaged, std::vector<AsciiString>& models, std::vector<AsciiString>& animations, std::vector<AsciiString>& files)
{
	const Bool night = TheGlobalData->m_timeOfDay == TIME_OF_DAY_NIGHT;
	const Bool snowy = TheGlobalData->m_weather == WEATHER_SNOWY;
	const ModuleInfo& drawModules = thingTemplate->getDrawModuleInfo();
	for (Int i = 0; i < drawModules.getCount(); ++i)
	{
		const ModuleData* data = drawModules.getNthData(i);
		const W3DModelDrawModuleData* modelData = data != nullptr ? data->getAsW3DModelDrawModuleData() : nullptr;
		if (modelData == nullptr)
		{
			continue;
		}
		for (ModelConditionVector::const_iterator state = modelData->m_conditionStates.begin(); state != modelData->m_conditionStates.end(); ++state)
		{
			// The snow and night looks are left out on a map without them, because their textures are as large as the ones in use.
			if ((!night && isOnlyFor(*state, MODELCONDITION_NIGHT, MODELCONDITION_NIGHT, MODELCONDITION_NIGHT))
				|| (!snowy && isOnlyFor(*state, MODELCONDITION_SNOW, MODELCONDITION_SNOW, MODELCONDITION_SNOW))
				|| (!withDamaged && isOnlyFor(*state, MODELCONDITION_DAMAGED, MODELCONDITION_REALLY_DAMAGED, MODELCONDITION_RUBBLE)))
			{
				continue;
			}
			AsciiString file;
			if (!state->m_modelName.isEmpty())
			{
				addOnce(models, state->m_modelName);
				file.format("%s.w3d", state->m_modelName.str());
				addOnce(files, file);
			}
			for (W3DAnimationVector::const_iterator animation = state->m_animations.begin(); animation != state->m_animations.end(); ++animation)
			{
				// The asset manager loads an animation named skeleton.animation from the file named after the part behind the dot.
				addOnce(animations, animation->getName());
				const char* dot = strchr(animation->getName().str(), '.');
				if (dot != nullptr && dot[1] != '\0')
				{
					file.format("%s.w3d", dot + 1);
					addOnce(files, file);
				}
			}
		}
	}
}

void loadW3DAsset(const AsciiString& name, Bool animation)
{
	if (W3DDisplay::m_assetManager == nullptr)
	{
		return;
	}
	if (animation)
	{
		// Get_HAnim loads the animation only when the asset manager does not hold it yet.
		HAnimClass* handle = W3DDisplay::m_assetManager->Get_HAnim(name.str());
		if (handle != nullptr)
		{
			handle->Release_Ref();
		}
		return;
	}
	AsciiString file;
	file.format("%s.w3d", name.str());
	W3DDisplay::m_assetManager->Load_3D_Assets(file.str());
}

// Walks the chunks of a model file: a mesh holds a list of textures. Each entry is kept whole, for Load_Texture below.
void listTexturesIn(const char* data, size_t size, std::vector<GenOnlineAssetWarmer::ModelTexture>& textures)
{
	while (size >= sizeof(ChunkHeader))
	{
		ChunkHeader header;
		memcpy(&header, data, sizeof(header));
		const char* content = data + sizeof(header);
		const size_t length = header.Get_Size();
		if (length > size - sizeof(header))
		{
			return;	// not a chunk
		}
		const UnsignedInt type = header.Get_Type();
		if (type == W3D_CHUNK_MESH || type == W3D_CHUNK_TEXTURES)
		{
			listTexturesIn(content, length, textures);
		}
		else if (type == W3D_CHUNK_TEXTURE && length > sizeof(header))
		{
			memcpy(&header, content, sizeof(header));
			const size_t nameLength = header.Get_Size();
			const char* name = content + sizeof(header);
			if (header.Get_Type() == W3D_CHUNK_TEXTURE_NAME && nameLength > 0 && nameLength < 256 && nameLength <= length - sizeof(header) && name[0] != '\0' && name[nameLength - 1] == '\0')
			{
				textures.push_back(GenOnlineAssetWarmer::ModelTexture { name, std::vector<char>(data, content + length) });
			}
		}
		data = content + length;
		size -= sizeof(header) + length;
	}
}

void listW3DTextures(const std::vector<char>& w3dFile, std::vector<GenOnlineAssetWarmer::ModelTexture>& textures)
{
	listTexturesIn(w3dFile.data(), w3dFile.size(), textures);
}

// Looks where W3DFileSystem looks: the language's folder first, a loose file before an archive, .dds before .tga.
Bool findTextureFiles(const AsciiString& name, std::vector<GenOnlineAssetWarmer::DiskFile>& files)
{
	StringClass key(name.str());
	_strlwr(key.Peek_Buffer());
	const char* dot = strrchr(name.str(), '.');
	if (dot == nullptr || W3DDisplay::m_assetManager == nullptr || W3DDisplay::m_assetManager->Texture_Hash().Get(key) != nullptr)
	{
		return FALSE;
	}
	AsciiString folders[2];
	folders[0].format("Data/%s/%s", GetRegistryLanguage().str(), TGA_DIR_PATH);
	folders[1] = TGA_DIR_PATH;
	const AsciiString base(std::string(name.str(), dot - name.str()).c_str());
	for (Int i = 0; i < 4; ++i)
	{
		AsciiString path = folders[i % 2];
		path.concat(base);
		path.concat(i < 2 ? ".dds" : ".tga");
		if (TheFileSystem->doesFileExist(path.str()))
		{
			GenOnlineAssetWarmer::DiskFile file = { path, 0, 0 };
			if (TheLocalFileSystem->doesFileExist(path.str()) || TheArchiveFileSystem->findFileOnDisk(path, &file.path, &file.offset, &file.size))
			{
				files.push_back(file);
			}
			break;
		}
	}
	std::vector<AsciiString> normalMaps;
	W3DRemaster_NormalMapFiles(name.str(), normalMaps);
	for (std::vector<AsciiString>::const_iterator path = normalMaps.begin(); path != normalMaps.end(); ++path)
	{
		files.push_back(GenOnlineAssetWarmer::DiskFile { *path, 0, 0 });
	}
	return TRUE;
}

void loadW3DTexture(const GenOnlineAssetWarmer::ModelTexture& texture)
{
	RAMFileClass file(const_cast<char*>(texture.description.data()), static_cast<int>(texture.description.size()));
	file.Open();
	ChunkLoadClass chunks(&file);
	TextureClass* loaded = Load_Texture(chunks);	// the asset manager keeps it
	REF_PTR_RELEASE(loaded);
}

void loadW3DPicture(const AsciiString& name, Bool commandBar)
{
	TextureClass* loaded = commandBar ? Render2DClass::Get_UI_Texture(name.str()) : W3DDisplay::m_assetManager->Get_Texture(name.str());
	REF_PTR_RELEASE(loaded);
}

bool areNormalMapsRead(const char* textureName)
{
	std::vector<AsciiString> files;
	W3DRemaster_NormalMapFiles(textureName, files);
	return GenOnlineAssetWarmer::readAhead(files);
}

void prepareW3DEffects()
{
	W3DRemasterGrass_Prepare();
	W3DRemaster_PrepareTrackDust();
}

}

void GenOnlineRegisterW3DAssetFiles()
{
	GenOnlineAssetWarmer::setDevice(GenOnlineAssetWarmer::Device { &collectW3DAssetFiles, &loadW3DAsset, &listW3DTextures, &findTextureFiles, &loadW3DTexture, &loadW3DPicture, &prepareW3DEffects });
	TextureLoader::Remaster_Linked_Files_Read = &areNormalMapsRead;
}
