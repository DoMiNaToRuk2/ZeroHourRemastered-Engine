// Zero Hour Remastered: client-only work done while a map loads instead of at its first use in the match (no hitch then).
#pragma once

/// Building break-up: reads its tables and loads the debris models now (when the feature is on); was at the first collapse.
void W3DRemasterDebris_Prepare();
