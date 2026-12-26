#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine

#include "GameClient/GenOnlineAssetWarmer.h"

#include "Common/ArchiveFileSystem.h"
#include "Common/AudioEventInfo.h"
#include "Common/AudioSettings.h"
#include "Common/FileSystem.h"
#include "Common/GameAudio.h"
#include "Common/GlobalData.h"
#include "Common/Player.h"
#include "Common/PlayerList.h"
#include "Common/Registry.h"
#include "Common/ThingFactory.h"
#include "Common/ThingTemplate.h"
#include "GameClient/ControlBar.h"
#include "GameClient/Image.h"
#include "GameClient/ParticleSys.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/Weapon.h"
#include "GameLogic/WeaponSet.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <list>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace
{

using GenOnlineAssetWarmer::ModelTexture;

struct DiskRead
{
	std::string path;
	UnsignedInt offset;
	UnsignedInt size;	// 0 = the whole file
	std::vector<char>* content;	// gets a copy of the bytes, unless it is null
};

// Reading the bytes leaves them in the cache of the operating system, so the load on the main thread does not wait for the
// disk, nor for a virus scanner that checks a file the first time it is opened.
class DiskReader
{
public:
	~DiskReader()
	{
		stop();
	}

	void submit(DiskRead read)
	{
		if (!m_thread.joinable())
		{
			m_thread = std::thread(&DiskReader::run, this);
		}
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			m_reads.push_back(std::move(read));
		}
		m_wake.notify_one();
		++m_submitted;
	}

	// Reads finish in the order they were submitted, so every read up to this count is done.
	UnsignedInt completed() const
	{
		return m_completed.load(std::memory_order_acquire);
	}

	UnsignedInt submitted() const
	{
		return m_submitted;
	}

	void stop()
	{
		if (m_thread.joinable())
		{
			{
				std::lock_guard<std::mutex> lock(m_mutex);
				m_stop = true;
			}
			m_wake.notify_one();
			m_thread.join();
		}
		m_stop = false;
		m_reads.clear();
		m_submitted = 0;
		m_completed.store(0, std::memory_order_release);
	}

private:
	void run()
	{
		std::vector<char> buffer(256 * 1024);
		FILE* file = nullptr;
		std::string openPath;
		for (;;)
		{
			DiskRead read;
			{
				std::unique_lock<std::mutex> lock(m_mutex);
				m_wake.wait(lock, [this] { return m_stop || !m_reads.empty(); });
				if (m_stop)
				{
					break;
				}
				read = std::move(m_reads.front());
				m_reads.pop_front();
			}

			if (read.path != openPath)
			{
				if (file != nullptr)
				{
					fclose(file);
				}
				file = fopen(read.path.c_str(), "rb");
				openPath = read.path;
			}
			if (file != nullptr && _fseeki64(file, read.offset, SEEK_SET) == 0)
			{
				size_t remaining = read.size != 0 ? read.size : SIZE_MAX;
				while (remaining > 0 && !m_stop)
				{
					const size_t got = fread(buffer.data(), 1, std::min(remaining, buffer.size()), file);
					if (got == 0)
					{
						break;
					}
					if (read.content != nullptr)
					{
						read.content->insert(read.content->end(), buffer.data(), buffer.data() + got);
					}
					remaining -= got;
				}
			}
			m_completed.fetch_add(1, std::memory_order_release);
		}
		if (file != nullptr)
		{
			fclose(file);
		}
	}

	std::thread m_thread;
	std::mutex m_mutex;
	std::condition_variable m_wake;
	std::deque<DiskRead> m_reads;
	std::atomic<bool> m_stop { false };
	UnsignedInt m_submitted = 0;
	std::atomic<UnsignedInt> m_completed { 0 };
};

// The structure, unit or projectile whose files are being read or whose assets are being loaded.
struct Job
{
	const ThingTemplate* thing;
	Bool withDamaged;
	Bool texturesListed;
	UnsignedInt ticket;	// its files are read when the reader has completed this many
	std::vector<std::pair<AsciiString, Bool> > assets;	// name, is an animation
	std::deque<std::vector<char> > modelFiles;	// a deque, because the reader fills them while more are added
	std::vector<ModelTexture> textures;	// without a description: pictures
	Bool commandBar;	// the pictures are the command bar's, not the particles'
	size_t nextTexture, nextAsset;
};

struct Waiting
{
	const ThingTemplate* thing;
	Bool withDamaged;
};

const size_t JOBS_AHEAD = 3;	// so many things are read ahead during play
const size_t JOBS_AHEAD_LOADING = 12;	// and during the loading screen
const std::chrono::milliseconds FRAME_BUDGET(2);
const std::chrono::milliseconds LOADING_SCREEN_BUDGET(3000);

GenOnlineAssetWarmer::Device s_device = {};
Bool s_active = false;
std::deque<const ThingTemplate*> s_requests;
std::deque<Waiting> s_background;
std::unordered_set<const ThingTemplate*> s_queued;
std::unordered_set<std::string> s_readFiles;
std::unordered_set<std::string> s_loadedAssets;
std::unordered_map<std::string, UnsignedInt> s_readAhead;	// file -> its place in the reader's queue
std::list<Job> s_jobs;
DiskReader s_soundReader;
Bool s_soundsRead = FALSE;
DiskReader s_reader;	// after the jobs, because it writes into them until it is stopped

Bool isRunning()
{
	return s_active && TheGameLogic != nullptr && TheGameLogic->isInGame() && !TheGameLogic->isInShellGame();
}

std::string lowerCase(const AsciiString& name)
{
	std::string lower(name.str());
	std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	return lower;
}

void requestBehind(const ThingTemplate* thingTemplate)
{
	if (thingTemplate != nullptr && s_queued.insert(thingTemplate).second)
	{
		s_requests.push_back(thingTemplate);
	}
}

// A unit fires its projectiles only after it appears, so they follow it in the queue.
void requestProjectiles(const ThingTemplate* thingTemplate)
{
	const WeaponTemplateSetVector& sets = thingTemplate->getWeaponTemplateSets();
	for (WeaponTemplateSetVector::const_iterator set = sets.begin(); set != sets.end(); ++set)
	{
		for (Int slot = 0; slot < WEAPONSLOT_COUNT; ++slot)
		{
			const WeaponTemplate* weapon = set->getNth(static_cast<WeaponSlotType>(slot));
			if (weapon != nullptr)
			{
				requestBehind(weapon->getProjectileTemplate());
			}
		}
	}
}

Bool takeNext(Waiting& next)
{
	if (!s_requests.empty())
	{
		next = Waiting { s_requests.front(), TRUE };
		s_requests.pop_front();
		return TRUE;
	}
	if (!s_background.empty())
	{
		next = s_background.front();
		s_background.pop_front();
		return TRUE;
	}
	return FALSE;
}

void beginJob(const Waiting& waiting)
{
	s_jobs.push_back(Job { waiting.thing, waiting.withDamaged });
	Job& job = s_jobs.back();
	std::vector<AsciiString> models;
	std::vector<AsciiString> animations;
	std::vector<AsciiString> files;
	s_device.collect(waiting.thing, waiting.withDamaged, models, animations, files);

	for (std::vector<AsciiString>::const_iterator model = models.begin(); model != models.end(); ++model)
	{
		if (s_loadedAssets.insert("m:" + lowerCase(*model)).second)
		{
			job.assets.push_back(std::make_pair(*model, FALSE));
		}
	}
	for (std::vector<AsciiString>::const_iterator animation = animations.begin(); animation != animations.end(); ++animation)
	{
		if (s_loadedAssets.insert("a:" + lowerCase(*animation)).second)
		{
			job.assets.push_back(std::make_pair(*animation, TRUE));
		}
	}
	for (std::vector<AsciiString>::const_iterator file = files.begin(); file != files.end(); ++file)
	{
		if (!s_readFiles.insert(lowerCase(*file)).second)
		{
			continue;
		}
		AsciiString archivedName = W3D_DIR_PATH;
		archivedName.concat(*file);
		AsciiString diskPath;
		UnsignedInt offset = 0;
		UnsignedInt size = 0;
		if (TheArchiveFileSystem != nullptr && TheArchiveFileSystem->findFileOnDisk(archivedName, &diskPath, &offset, &size) && size > 0)
		{
			job.modelFiles.emplace_back();
			s_reader.submit(DiskRead { diskPath.str(), offset, size, &job.modelFiles.back() });
		}
	}
	job.ticket = s_reader.submitted();
}

// Starts reading the files of the textures that are not loaded yet.
void readTextures(Job& job, std::vector<ModelTexture>& textures)
{
	for (std::vector<ModelTexture>::iterator texture = textures.begin(); texture != textures.end(); ++texture)
	{
		std::vector<GenOnlineAssetWarmer::DiskFile> files;
		if (!s_loadedAssets.insert("t:" + lowerCase(texture->name)).second || !s_device.findTextureFiles(texture->name, files))
		{
			continue;
		}
		for (std::vector<GenOnlineAssetWarmer::DiskFile>::const_iterator file = files.begin(); file != files.end(); ++file)
		{
			s_reader.submit(DiskRead { file->path.str(), file->offset, file->size, nullptr });
		}
		job.textures.push_back(*texture);
	}
	job.ticket = s_reader.submitted();
}

// The model files are read: starts reading the textures they name.
void listTextures(Job& job)
{
	std::vector<ModelTexture> textures;
	for (std::deque<std::vector<char> >::const_iterator file = job.modelFiles.begin(); file != job.modelFiles.end(); ++file)
	{
		s_device.listTextures(*file, textures);
	}
	job.modelFiles.clear();
	readTextures(job, textures);
	job.texturesListed = TRUE;
}

// Keeps the reader busy and loads what is read until the budget is spent. TRUE = something was loaded.
Bool work(size_t jobsAhead, std::chrono::milliseconds budget)
{
	const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
	Waiting next;
	if (s_jobs.size() < jobsAhead && takeNext(next))
	{
		beginJob(next);
	}
	for (std::list<Job>::iterator job = s_jobs.begin(); job != s_jobs.end(); ++job)
	{
		if (!job->texturesListed && s_reader.completed() >= job->ticket)
		{
			listTextures(*job);
		}
	}

	Bool loaded = FALSE;
	while (!s_jobs.empty() && s_jobs.front().texturesListed && s_reader.completed() >= s_jobs.front().ticket)
	{
		// One texture or model can take several milliseconds, so a frame stops once its budget is spent.
		Job& job = s_jobs.front();
		while (job.nextTexture < job.textures.size() || job.nextAsset < job.assets.size())
		{
			if (std::chrono::steady_clock::now() - start >= budget)
			{
				return loaded;
			}
			if (job.nextTexture < job.textures.size())
			{
				const ModelTexture& texture = job.textures[job.nextTexture++];
				if (texture.description.empty())
				{
					s_device.loadPicture(texture.name, job.commandBar);
				}
				else
				{
					s_device.loadTexture(texture);
				}
			}
			else
			{
				s_device.load(job.assets[job.nextAsset].first, job.assets[job.nextAsset].second);
				++job.nextAsset;
			}
			loaded = TRUE;
		}
		if (job.thing != nullptr)
		{
			requestProjectiles(job.thing);
		}
		s_jobs.pop_front();
	}
	return loaded;
}

void addSoundFiles(const std::vector<AsciiString>& names, std::vector<DiskRead>& files)
{
	const AudioSettings* settings = TheAudio->getAudioSettings();
	for (std::vector<AsciiString>::const_iterator name = names.begin(); name != names.end(); ++name)
	{
		// the same places as AudioEventRTS::adjustForLocalization
		AsciiString path;
		path.format("%s\\%s\\%s\\%s.%s", settings->m_audioRoot.str(), settings->m_soundsFolder.str(), GetRegistryLanguage().str(), name->str(), settings->m_soundsExtension.str());
		if (!TheFileSystem->doesFileExist(path.str()))
		{
			path.format("%s\\%s\\%s.%s", settings->m_audioRoot.str(), settings->m_soundsFolder.str(), name->str(), settings->m_soundsExtension.str());
		}
		AsciiString diskPath;
		UnsignedInt offset = 0;
		UnsignedInt size = 0;
		if (TheArchiveFileSystem->findFileOnDisk(path, &diskPath, &offset, &size) && size > 0)
		{
			files.push_back(DiskRead { diskPath.str(), offset, size, nullptr });
		}
	}
}

// Reads the archives' sound effects and voices once, in the menu, because each first one of a match would wait for the disk.
// Neighbours are read as one piece, which a hard disk does in seconds.
void readSounds()
{
	std::vector<DiskRead> files;
	const AudioEventInfoHash& events = TheAudio->getAllAudioEvents();
	for (AudioEventInfoHash::const_iterator event = events.begin(); event != events.end(); ++event)
	{
		if (event->second != nullptr && event->second->m_soundType == AT_SoundEffect)
		{
			addSoundFiles(event->second->m_sounds, files);
			addSoundFiles(event->second->m_attackSounds, files);
			addSoundFiles(event->second->m_decaySounds, files);
		}
	}
	std::sort(files.begin(), files.end(), [](const DiskRead& a, const DiskRead& b) { return a.path != b.path ? a.path < b.path : a.offset < b.offset; });
	const UnsignedInt gap = 256 * 1024;
	for (size_t i = 0; i < files.size();)
	{
		DiskRead piece = files[i];
		for (++i; i < files.size() && files[i].path == piece.path && files[i].offset <= piece.offset + piece.size + gap; ++i)
		{
			piece.size = std::max(piece.size, files[i].offset + files[i].size - piece.offset);
		}
		s_soundReader.submit(piece);
	}
}

void addPicture(std::vector<ModelTexture>& pictures, const Image* image)
{
	if (image != nullptr && !BitIsSet(image->getStatus(), IMAGE_STATUS_RAW_TEXTURE) && !image->getFilename().isEmpty())
	{
		pictures.push_back(ModelTexture { image->getFilename() });
	}
}

void startPictures(std::vector<ModelTexture>& pictures, Bool commandBar)
{
	s_jobs.push_back(Job { nullptr, FALSE, TRUE });
	s_jobs.back().commandBar = commandBar;
	readTextures(s_jobs.back(), pictures);
}

// The command bar shows these when the player selects or builds one of the things.
void readPictures(const std::vector<const ThingTemplate*>& things)
{
	std::vector<ModelTexture> pictures;
	for (std::vector<const ThingTemplate*>::const_iterator thing = things.begin(); thing != things.end(); ++thing)
	{
		addPicture(pictures, (*thing)->getSelectedPortraitImage());
		addPicture(pictures, (*thing)->getButtonImage());
		const CommandSet* commands = TheControlBar != nullptr ? TheControlBar->findCommandSet((*thing)->friend_getCommandSetString()) : nullptr;
		for (Int i = 0; commands != nullptr && i < MAX_COMMANDS_PER_SET; ++i)
		{
			const CommandButton* button = commands->getCommandButton(i);
			addPicture(pictures, button != nullptr ? button->getButtonImage() : nullptr);
		}
	}
	startPictures(pictures, TRUE);
}

// Smoke, dust and fire: all of them, because they are few and small, and any fight shows most of them.
void readParticles()
{
	std::vector<ModelTexture> pictures;
	for (ParticleSystemManager::TemplateMap::const_iterator it = TheParticleSystemManager->beginParticleSystemTemplate(); it != TheParticleSystemManager->endParticleSystemTemplate(); ++it)
	{
		if (it->second != nullptr && !it->second->getPictureName().isEmpty())
		{
			pictures.push_back(ModelTexture { it->second->getPictureName() });
		}
	}
	startPictures(pictures, FALSE);
}

}

void GenOnlineAssetWarmer::setDevice(const Device& device)
{
	s_device = device;
}

// 0 Hour Remastered: also called when a match is cleared, because things made by a map's own map.ini are deleted then.
void GenOnlineAssetWarmer::reset()
{
	s_reader.stop();
	s_jobs.clear();
	s_requests.clear();
	s_background.clear();
	s_queued.clear();
	s_readFiles.clear();
	s_loadedAssets.clear();
	s_readAhead.clear();
	s_active = FALSE;
}

void GenOnlineAssetWarmer::shutdown()
{
	reset();
	s_soundReader.stop();
}

void GenOnlineAssetWarmer::startGame()
{
	reset();
	s_active = s_device.collect != nullptr && TheGlobalData != nullptr && !TheGlobalData->m_headless;
	if (!s_active)
	{
		return;
	}

	s_device.prepareEffects();
	if (TheGameLogic->isInShellGame())
	{
		return;	// nothing is built behind the main menu
	}

	std::vector<AsciiString> sides;
	for (Int i = 0; i < ThePlayerList->getPlayerCount(); ++i)
	{
		const Player* player = ThePlayerList->getNthPlayer(i);
		if (player != nullptr && !player->getSide().isEmpty() && std::find(sides.begin(), sides.end(), player->getSide()) == sides.end())
		{
			sides.push_back(player->getSide());
		}
	}

	const Player* localPlayer = ThePlayerList->getLocalPlayer();
	std::vector<const ThingTemplate*> structures;
	std::vector<const ThingTemplate*> others;
	std::vector<const ThingTemplate*> own;
	for (const ThingTemplate* thingTemplate = TheThingFactory->firstTemplate(); thingTemplate != nullptr; thingTemplate = thingTemplate->friend_getNextTemplate())
	{
		if (thingTemplate->getBuildable() == BSTATUS_NO || thingTemplate->friend_getBuildCost() <= 0)
		{
			continue;
		}
		if (std::find(sides.begin(), sides.end(), thingTemplate->getDefaultOwningSide()) == sides.end())
		{
			continue;
		}
		(thingTemplate->isKindOf(KINDOF_STRUCTURE) ? structures : others).push_back(thingTemplate);
		if (localPlayer != nullptr && thingTemplate->getDefaultOwningSide() == localPlayer->getSide())
		{
			own.push_back(thingTemplate);
		}
	}

	// Cheap things go first within each group, because they are the ones built early.
	const auto cheaper = [](const ThingTemplate* a, const ThingTemplate* b) { return a->friend_getBuildCost() < b->friend_getBuildCost(); };
	std::stable_sort(structures.begin(), structures.end(), cheaper);
	std::stable_sort(others.begin(), others.end(), cheaper);

	// The loading screen stays up until the undamaged structures are loaded, because a structure or its see-through preview
	// appears the moment it is asked for. An AI player places one on the first logic frame. On a slow disk the rest follows
	// in the background, where only the reading takes longer.
	readPictures(own);
	readParticles();
	for (std::vector<const ThingTemplate*>::const_iterator thing = structures.begin(); thing != structures.end(); ++thing)
	{
		s_background.push_back(Waiting { *thing, FALSE });
	}
	const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
	while ((!s_jobs.empty() || !s_background.empty()) && std::chrono::steady_clock::now() - start < LOADING_SCREEN_BUDGET)
	{
		if (!work(JOBS_AHEAD_LOADING, std::chrono::milliseconds(50)))
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
	}

	for (std::vector<const ThingTemplate*>::const_iterator thing = others.begin(); thing != others.end(); ++thing)
	{
		s_background.push_back(Waiting { *thing, FALSE });
	}
	structures.insert(structures.end(), others.begin(), others.end());
	for (std::vector<const ThingTemplate*>::const_iterator thing = structures.begin(); thing != structures.end(); ++thing)
	{
		s_background.push_back(Waiting { *thing, TRUE });
	}
}

void GenOnlineAssetWarmer::request(const ThingTemplate* thingTemplate)
{
	if (!s_active || thingTemplate == nullptr || !s_queued.insert(thingTemplate).second)
	{
		return;
	}
	s_requests.push_front(thingTemplate);
}

Bool GenOnlineAssetWarmer::readAhead(const std::vector<AsciiString>& files)
{
	Bool read = TRUE;
	for (std::vector<AsciiString>::const_iterator file = files.begin(); isRunning() && file != files.end(); ++file)
	{
		UnsignedInt& ticket = s_readAhead[file->str()];
		if (ticket == 0)
		{
			s_reader.submit(DiskRead { file->str(), 0, 0, nullptr });
			ticket = s_reader.submitted();
		}
		read = read && s_reader.completed() >= ticket;
	}
	return read;
}

void GenOnlineAssetWarmer::update()
{
	if (!s_soundsRead && s_device.collect != nullptr && TheAudio != nullptr && !TheGlobalData->m_headless)
	{
		s_soundsRead = TRUE;
		readSounds();
	}
	if (!isRunning())
	{
		return;
	}

	work(JOBS_AHEAD, FRAME_BUDGET);
}
