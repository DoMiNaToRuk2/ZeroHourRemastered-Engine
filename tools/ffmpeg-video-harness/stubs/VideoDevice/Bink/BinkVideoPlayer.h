#pragma once
#include "GameClient/VideoPlayer.h"
class BinkVideoPlayer : public VideoPlayer
{
public:
	virtual void setVolume(Real) override {}
};
