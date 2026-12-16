// Zero Hour Remastered: client-only work done while a map loads instead of at its first use in the match (no hitch then).
#pragma once

/// Building break-up: reads its tables and loads the debris models now (when the feature is on); was at the first collapse.
void W3DRemasterDebris_Prepare();

/// The renderer's lit particles, scene lights, heat haze and night lights objects (W3DRemasterRenderTools.cpp); were made at
/// their first use in the match (the first explosion, heat source or night). Not in headless runs.
void W3DRemasterFeatures_Prepare();
