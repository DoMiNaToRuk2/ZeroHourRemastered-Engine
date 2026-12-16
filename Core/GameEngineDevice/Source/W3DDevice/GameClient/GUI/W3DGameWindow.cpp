/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2025 Electronic Arts Inc.
**
**	This program is free software: you can redistribute it and/or modify
**	it under the terms of the GNU General Public License as published by
**	the Free Software Foundation, either version 3 of the License, or
**	(at your option) any later version.
**
**	This program is distributed in the hope that it will be useful,
**	but WITHOUT ANY WARRANTY; without even the implied warranty of
**	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
**	GNU General Public License for more details.
**
**	You should have received a copy of the GNU General Public License
**	along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

////////////////////////////////////////////////////////////////////////////////
//																																						//
//  (c) 2001-2003 Electronic Arts Inc.																				//
//																																						//
////////////////////////////////////////////////////////////////////////////////

// FILE: W3DGameWindow.cpp ////////////////////////////////////////////////////
//-----------------------------------------------------------------------------
//
//                       Westwood Studios Pacific.
//
//                       Confidential Information
//                Copyright (C) 2001 - All Rights Reserved
//
//-----------------------------------------------------------------------------
//
// Project:   RTS3
//
// File name: W3DGameWindow.cpp
//
// Created:   Colin Day, June 2001
//
// Desc:      W3D implementation of a game window
//
//-----------------------------------------------------------------------------
///////////////////////////////////////////////////////////////////////////////

// SYSTEM INCLUDES ////////////////////////////////////////////////////////////
#include <stdlib.h>
#include <string.h>
#include <vector>

// USER INCLUDES //////////////////////////////////////////////////////////////
#include "GameClient/Gadget.h"
#if defined(GENONLINE)
#include "GameClient/GadgetListBox.h"
#include "Common/GOUIColors.h"
#endif
#include "GameClient/GameWindowGlobal.h"
#include "GameClient/Image.h"
#include "GameClient/Shell.h"
#include "GameClient/ZhrMenuStyle.h"
#include "W3DDevice/GameClient/W3DGameWindow.h"
#include "W3DDevice/GameClient/W3DGameWindowManager.h"
#include "W3DDevice/GameClient/W3DDisplay.h"
#include "WW3D2/ww3d.h"

// DEFINES ////////////////////////////////////////////////////////////////////
enum
{
	BORDER_CORNER_SIZE	= 15,
	BORDER_LINE_SIZE		= 20,
};

// PRIVATE TYPES //////////////////////////////////////////////////////////////

///////////////////////////////////////////////////////////////////////////////
// PRIVATE DATA ///////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////
static Bool bordersInit = FALSE;
static const Image *borderPieces[NUM_BORDER_PIECES] = { nullptr };

// PUBLIC DATA ////////////////////////////////////////////////////////////////

// PRIVATE PROTOTYPES /////////////////////////////////////////////////////////

bool RemasterModernMenu_On();	// GlobalData.cpp: Options.ini RemasterModernMenu / -remasterModernMenu on|off
extern void (*TheZhrGridFrameDraw)( Int x, Int y, Int w, Int h, UnsignedInt alphaScale );	// GameWindowTransitionsStyles.cpp

// Zero Hour Remastered (modern menus) ========================================
// The blue grid frame of the shell menus (every window whose image is "MainMenuRuler", 15 menu WNDs) is drawn here at
// screen resolution instead of the stretched 800x600 texture: crisp 1-px grid lines with SQUARE cells in a dark band on
// all four edges (band = 43/600 of the window height, as the old art), ruler ticks along the inner edge, a bright inner
// line with a soft glow and light-blue corner brackets. The geometry is a list of plain rectangles built once per window
// rectangle and drawn in one 2D batch (one draw call). Client drawing only.
//=============================================================================
namespace
{
	struct ZhrRect
	{
		Int x, y, w, h;
		UnsignedInt color;
	};

	inline Int zhrRound( Real v ) { return (Int)( v + 0.5f ); }
	inline UnsignedInt zhrArgb( UnsignedInt a, UnsignedInt rgb ) { return ( a << 24 ) | ( rgb & 0x00FFFFFF ); }

	void zhrAdd( std::vector<ZhrRect> &out, Int x, Int y, Int w, Int h, UnsignedInt color )
	{
		if( w <= 0 || h <= 0 )
			return;
		ZhrRect r = { x, y, w, h, color };
		out.push_back( r );
	}

	// rectangle outline of thickness t whose OUTER edge is (xa,ya)-(xb,yb)
	void zhrAddRing( std::vector<ZhrRect> &out, Int xa, Int ya, Int xb, Int yb, Int t, UnsignedInt color )
	{
		zhrAdd( out, xa, ya, xb - xa, t, color );
		zhrAdd( out, xa, yb - t, xb - xa, t, color );
		zhrAdd( out, xa, ya + t, t, yb - ya - 2 * t, color );
		zhrAdd( out, xb - t, ya + t, t, yb - ya - 2 * t, color );
	}

	void zhrBuildGridFrame( std::vector<ZhrRect> &out, Int x0, Int y0, Int W, Int H, Bool brackets )
	{
		out.clear();
		if( W < 64 || H < 64 )
			return;
		const Real s = (Real)H / 900.0f;			// the approved mock-up was drawn at 1600x900
		const Int b = (Int)( (Real)H * 43.0f / 600.0f );	// band, as the old art (43 of 600)
		const Int c = ( (Int)( (Real)b / 2.2f ) > 4 ) ? (Int)( (Real)b / 2.2f ) : 4;	// square cell
		const UnsignedInt BAND = zhrArgb( 150, 0x06091A );
		const UnsignedInt GRID = zhrArgb( 150, 0x2F37A8 );
		const UnsignedInt TICK = zhrArgb( 230, 0x4655E6 );
		const UnsignedInt GLOW = 0x3C50FF;
		const UnsignedInt INNER = zhrArgb( 255, 0x788CFF );
		const UnsignedInt BRACKET = zhrArgb( 255, 0xAABEFF );

		// dark translucent band on all four edges
		zhrAdd( out, x0, y0, W, b, BAND );
		zhrAdd( out, x0, y0 + H - b, W, b, BAND );
		zhrAdd( out, x0, y0 + b, b, H - 2 * b, BAND );
		zhrAdd( out, x0 + W - b, y0 + b, b, H - 2 * b, BAND );

		// 1-px grid with square cells, only inside the band
		for( Int gx = 0; gx < W; gx += c )
		{
			if( gx < b || gx >= W - b )
				zhrAdd( out, x0 + gx, y0, 1, H, GRID );
			else
			{
				zhrAdd( out, x0 + gx, y0, 1, b, GRID );
				zhrAdd( out, x0 + gx, y0 + H - b, 1, b, GRID );
			}
		}
		for( Int gy = 0; gy < H; gy += c )
		{
			if( gy < b || gy >= H - b )
				zhrAdd( out, x0, y0 + gy, W, 1, GRID );	// full rows; the crossings read as grid nodes
			else
			{
				zhrAdd( out, x0, y0 + gy, b, 1, GRID );
				zhrAdd( out, x0 + W - b, y0 + gy, b, 1, GRID );
			}
		}

		// ruler ticks along the inner edge of the band (long every 10th, medium every 5th)
		const Int sp = zhrRound( 6.0f * s ) > 4 ? zhrRound( 6.0f * s ) : 4;
		const Int lLong = zhrRound( 10.0f * s ) > 4 ? zhrRound( 10.0f * s ) : 4;
		const Int lMed = zhrRound( 6.0f * s ) > 3 ? zhrRound( 6.0f * s ) : 3;
		const Int lShort = zhrRound( 3.0f * s ) > 2 ? zhrRound( 3.0f * s ) : 2;
		const Int tw = H >= 2000 ? 2 : 1;
		Int k = 0;
		for( Int x = x0 + b; x < x0 + W - b; x += sp, ++k )
		{
			const Int L = ( k % 10 == 0 ) ? lLong : ( ( k % 5 == 0 ) ? lMed : lShort );
			zhrAdd( out, x, y0 + b - L, tw, L, TICK );
			zhrAdd( out, x, y0 + H - b, tw, L, TICK );
		}
		k = 0;
		for( Int y = y0 + b; y < y0 + H - b; y += sp, ++k )
		{
			const Int L = ( k % 10 == 0 ) ? lLong : ( ( k % 5 == 0 ) ? lMed : lShort );
			zhrAdd( out, x0 + b - L, y, L, tw, TICK );
			zhrAdd( out, x0 + W - b, y, L, tw, TICK );
		}

		// bright inner line with a soft blue glow on both sides
		const Int lw = ( (Int)( 2.0f * (Real)H / 1080.0f ) > 2 ) ? (Int)( 2.0f * (Real)H / 1080.0f ) : 2;
		const Int ia = x0 + b - lw / 2, ib = y0 + b - lw / 2;
		const Int ic = x0 + W - b + ( lw - lw / 2 ), id = y0 + H - b + ( lw - lw / 2 );
		const Int gw = zhrRound( 4.0f * s ) > 3 ? zhrRound( 4.0f * s ) : 3;
		for( Int i = 1; i <= gw; ++i )
		{
			const Real f = 1.0f - (Real)i / (Real)( gw + 1 );
			const UnsignedInt a = (UnsignedInt)( 120.0f * f * f + 0.5f );
			if( a == 0 )
				continue;
			zhrAddRing( out, ia - i, ib - i, ic + i, id + i, 1, zhrArgb( a, GLOW ) );	// outside
			zhrAddRing( out, ia + lw + i - 1, ib + lw + i - 1, ic - lw - i + 1, id - lw - i + 1, 1, zhrArgb( a, GLOW ) );	// inside
		}
		zhrAddRing( out, ia, ib, ic, id, lw, INNER );

		// light-blue corner brackets at the four inner corners, on the main menu only: the other menus put their own panel
		// frame right against the inner line, where a bracket sits a few pixels off the panel corner and reads as a doubled frame
		if( !brackets )
			return;
		const Int len = (Int)( (Real)b * 1.6f );
		const Int bw = ( zhrRound( 3.0f * (Real)H / 1080.0f ) > 3 ) ? zhrRound( 3.0f * (Real)H / 1080.0f ) : 3;
		const Int inset = zhrRound( 4.0f * s ) > 2 ? zhrRound( 4.0f * s ) : 2;
		const Int cx[ 4 ] = { x0 + b, x0 + W - b, x0 + b, x0 + W - b };
		const Int cy[ 4 ] = { y0 + b, y0 + b, y0 + H - b, y0 + H - b };
		const Int dx[ 4 ] = { 1, -1, 1, -1 };
		const Int dy[ 4 ] = { 1, 1, -1, -1 };
		for( Int i = 0; i < 4; ++i )
		{
			// horizontal arm: from cx+dx*inset to cx+dx*len, at row cy+dy*inset
			const Int hx = dx[ i ] > 0 ? cx[ i ] + inset : cx[ i ] - len;
			const Int hy = dy[ i ] > 0 ? cy[ i ] + inset : cy[ i ] - inset - bw;
			zhrAdd( out, hx, hy, len - inset, bw, BRACKET );
			// vertical arm (without the shared corner square)
			const Int vx = dx[ i ] > 0 ? cx[ i ] + inset : cx[ i ] - inset - bw;
			const Int vy = dy[ i ] > 0 ? cy[ i ] + inset + bw : cy[ i ] - len;
			zhrAdd( out, vx, vy, bw, len - inset - bw, BRACKET );
		}
	}

	void zhrDrawRects( const std::vector<ZhrRect> &rects, UnsignedInt alphaScale )
	{
		if( alphaScale == 0 )
			return;
		const Bool wasBatching = TheDisplay->isBatching();
		if( !wasBatching )
			TheDisplay->beginBatch();
		for( size_t i = 0; i < rects.size(); ++i )
		{
			UnsignedInt color = rects[ i ].color;
			if( alphaScale < 255 )
				color = ( ( ( ( color >> 24 ) * alphaScale + 127 ) / 255 ) << 24 ) | ( color & 0x00FFFFFF );
			TheDisplay->drawFillRect( rects[ i ].x, rects[ i ].y, rects[ i ].w, rects[ i ].h, color );
		}
		if( !wasBatching )
			TheDisplay->endBatch();
	}

	void zhrDrawGridFrameEx( Int x0, Int y0, Int W, Int H, UnsignedInt alphaScale, Bool brackets )
	{
		// a ruler window that (nearly) covers the screen gets the frame on the exact screen edges: the menu WNDs are not all
		// 0,0-800x600 (saveload 798x599, lanlobby/replay 799x600, mapselect/skirmish options start at x=1), so the band and
		// the grid pattern would otherwise stop short of the edge and shift from menu to menu
		const Int sw = (Int)TheDisplay->getWidth();
		const Int sh = (Int)TheDisplay->getHeight();
		if( sw > 0 && sh > 0 && W * 100 >= sw * 98 && H * 100 >= sh * 98 )
		{
			x0 = 0; y0 = 0; W = sw; H = sh;
		}
		static std::vector<ZhrRect> s_rects;
		static Int s_key[ 5 ] = { -1, -1, -1, -1, -1 };
		if( s_key[ 0 ] != x0 || s_key[ 1 ] != y0 || s_key[ 2 ] != W || s_key[ 3 ] != H || s_key[ 4 ] != (Int)brackets )
		{
			zhrBuildGridFrame( s_rects, x0, y0, W, H, brackets );
			s_key[ 0 ] = x0; s_key[ 1 ] = y0; s_key[ 2 ] = W; s_key[ 3 ] = H; s_key[ 4 ] = (Int)brackets;
		}
		zhrDrawRects( s_rects, alphaScale );
	}

	// the fade hook serves the main menu ruler only (MainMenuFade)
	void zhrDrawGridFrame( Int x0, Int y0, Int W, Int H, UnsignedInt alphaScale )
	{
		zhrDrawGridFrameEx( x0, y0, W, H, alphaScale, TRUE );
	}

	// GameWindowTransitionsStyles.cpp FadeTransition (MainMenuFade) fades the ruler window through this hook
	struct ZhrGridFrameHookInit
	{
		ZhrGridFrameHookInit() { TheZhrGridFrameDraw = &zhrDrawGridFrame; }
	} s_zhrGridFrameHookInit;

	bool zhrIsGridFrameImage( const Image *image )
	{
		return image != nullptr && strcmp( image->getName().str(), "MainMenuRuler" ) == 0;
	}

	// B5: shell panel boxes with the classic blue border (47,55,168) get small light-blue corner ticks over their
	// 1-px line. Shell only (in-game windows keep their look).
	// A corner a neighbouring panel already ticked this frame (two boxes sharing an edge, as the Skirmish medals and stats
	// boxes) is not ticked again, so the two Ls do not pile up into a blot.
	Bool zhrCornerTaken( Int px, Int py, Int tol )
	{
		static std::vector<ICoord2D> s_corners;
		static unsigned int s_frame = 0xFFFFFFFFu;
		const unsigned int frame = WW3D::Get_Frame_Count();
		if( frame != s_frame )
		{
			s_corners.clear();
			s_frame = frame;
		}
		for( size_t i = 0; i < s_corners.size(); ++i )
			if( abs( s_corners[ i ].x - px ) <= tol && abs( s_corners[ i ].y - py ) <= tol )
				return TRUE;
		ICoord2D c;
		c.x = px;
		c.y = py;
		s_corners.push_back( c );
		return FALSE;
	}

	void zhrDrawPanelCorners( Int x, Int y, Int w, Int h )
	{
		if( w < 24 || h < 24 )
			return;
		const Int H = (Int)TheDisplay->getHeight();
		const Int t = H >= 2000 ? 3 : 2;
		Int len = ( w < h ? w : h ) / 10;
		const Int maxLen = zhrRound( 14.0f * (Real)H / 1080.0f );
		if( len > maxLen )
			len = maxLen;
		if( len < 5 )
			len = 5;
		const UnsignedInt C = zhrArgb( 255, 0x788CFF );
		const Bool wasBatching = TheDisplay->isBatching();
		if( !wasBatching )
			TheDisplay->beginBatch();
		const Int tol = len / 2;
		// top-left, top-right, bottom-left, bottom-right (each an L of two bars)
		if( !zhrCornerTaken( x, y, tol ) )
		{
			TheDisplay->drawFillRect( x, y, len, t, C );
			TheDisplay->drawFillRect( x, y + t, t, len - t, C );
		}
		if( !zhrCornerTaken( x + w, y, tol ) )
		{
			TheDisplay->drawFillRect( x + w - len, y, len, t, C );
			TheDisplay->drawFillRect( x + w - t, y + t, t, len - t, C );
		}
		if( !zhrCornerTaken( x, y + h, tol ) )
		{
			TheDisplay->drawFillRect( x, y + h - t, len, t, C );
			TheDisplay->drawFillRect( x, y + h - len, t, len - t, C );
		}
		if( !zhrCornerTaken( x + w, y + h, tol ) )
		{
			TheDisplay->drawFillRect( x + w - len, y + h - t, len, t, C );
			TheDisplay->drawFillRect( x + w - t, y + h - len, t, len - t, C );
		}
		if( !wasBatching )
			TheDisplay->endBatch();
	}
}

///////////////////////////////////////////////////////////////////////////////
// PRIVATE FUNCTIONS //////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////

// initBorders ================================================================
//=============================================================================
static void initBorders()
{

	borderPieces[ BORDER_CORNER_UL ] =
						TheMappedImageCollection->findImageByName( "BorderCornerUL" );

	borderPieces[ BORDER_CORNER_UR ] =
						TheMappedImageCollection->findImageByName( "BorderCornerUR" );

	borderPieces[ BORDER_CORNER_LL ] =
						TheMappedImageCollection->findImageByName( "BorderCornerLL" );

	borderPieces[ BORDER_CORNER_LR ] =
						TheMappedImageCollection->findImageByName( "BorderCornerLR" );

	borderPieces[ BORDER_VERTICAL_LEFT ] =
						TheMappedImageCollection->findImageByName( "BorderLeft" );

	borderPieces[ BORDER_VERTICAL_LEFT_SHORT ] =
						TheMappedImageCollection->findImageByName( "BorderLeftShort" );

	borderPieces[ BORDER_HORIZONTAL_TOP ] =
						TheMappedImageCollection->findImageByName( "BorderTop" );

	borderPieces[ BORDER_HORIZONTAL_TOP_SHORT ] =
						TheMappedImageCollection->findImageByName( "BorderTopShort" );

	borderPieces[ BORDER_VERTICAL_RIGHT ] =
						TheMappedImageCollection->findImageByName( "BorderRight" );

	borderPieces[ BORDER_VERTICAL_RIGHT_SHORT ] =
						TheMappedImageCollection->findImageByName( "BorderRightShort" );

	borderPieces[ BORDER_HORIZONTAL_BOTTOM ] =
						TheMappedImageCollection->findImageByName( "BorderBottom" );

	borderPieces[ BORDER_HORIZONTAL_BOTTOM_SHORT ] =
						TheMappedImageCollection->findImageByName( "BorderBottomShort" );

	bordersInit = TRUE;

}

// W3DGameWindow::blitBorderRect ==============================================
//=============================================================================
void W3DGameWindow::blitBorderRect( Int x, Int y, Int width, Int height )
{
	Int Offset = 15;
	Int OffsetLower = 5;
	// init image loc if needed
	if( bordersInit == FALSE )
		initBorders();

	// save original x, y
	Int originalX = x;
	Int originalY = y;
	Int maxX = x + width;
	Int maxY = y + height;
	Int x2, y2;			// used for simultaneous drawing of line pairs
	Int size = 20;
	Int halfSize = size / 2;

	// Draw Horizontal Lines
	// All border pieces are based on a 10 pixel offset from the centerline
	y = originalY - Offset;
	y2 = maxY - OffsetLower;
	x2 = maxX - (OffsetLower + BORDER_LINE_SIZE);

	for( x=(originalX + OffsetLower); x <= x2; x += BORDER_LINE_SIZE )
	{

		TheDisplay->drawImage( borderPieces[ BORDER_HORIZONTAL_TOP ],
													 x, y, x + size, y + size );
		TheDisplay->drawImage( borderPieces[ BORDER_HORIZONTAL_BOTTOM ],
													 x, y2, x + size, y2 + size );

	}

	x2 = maxX - 5;//BORDER_CORNER_SIZE;

	// x == place to draw remainder if any
	if( (x2 - x) >= (BORDER_LINE_SIZE / 2) )
	{

		//Blit Half piece
		TheDisplay->drawImage( borderPieces[ BORDER_HORIZONTAL_TOP_SHORT ],
													 x, y, x + halfSize, y + size );
		TheDisplay->drawImage( borderPieces[ BORDER_HORIZONTAL_BOTTOM_SHORT ],
													 x, y2, x + halfSize, y2 + size );

		x += (BORDER_LINE_SIZE / 2);

	}

	// x2 - x ... must now be less than a half piece
	// check for equals and if not blit an adjusted half piece border pieces have
	// a two pixel repeat so we will blit one pixel over if necessary to line up
	// the art, but we'll cover-up the overlap with the corners
	if( x < x2 )
	{
		x -= ((BORDER_LINE_SIZE / 2) - (((x2 - x) + 1) & ~1));

		//Blit Half piece
		TheDisplay->drawImage( borderPieces[ BORDER_HORIZONTAL_TOP_SHORT ],
													 x, y, x + halfSize, y + size );
		TheDisplay->drawImage( borderPieces[ BORDER_HORIZONTAL_BOTTOM_SHORT ],
													 x, y2, x + halfSize, y2 + size );

	}

	// Draw Vertical Lines
	// All border pieces are based on a 10 pixel offset from the centerline
	x = originalX - Offset;
	x2 = maxX - OffsetLower;
	y2 = maxY - (OffsetLower + BORDER_LINE_SIZE);

	for( y=(originalY + OffsetLower); y <= y2; y += BORDER_LINE_SIZE )
	{

		TheDisplay->drawImage( borderPieces[ BORDER_VERTICAL_LEFT ],
													 x, y, x + size, y + size );
		TheDisplay->drawImage( borderPieces[ BORDER_VERTICAL_RIGHT ],
													 x2, y, x2 + size, y + size );

	}

	y2 = maxY - OffsetLower;//BORDER_CORNER_SIZE;

	// y == place to draw remainder if any
	if( (y2 - y) >= (BORDER_LINE_SIZE / 2) )
	{

		//Blit Half piece
		TheDisplay->drawImage( borderPieces[ BORDER_VERTICAL_LEFT_SHORT ],
													 x, y, x + size, y + halfSize );
		TheDisplay->drawImage( borderPieces[ BORDER_VERTICAL_RIGHT_SHORT ],
													 x2, y, x2 + size, y + halfSize );

		y += (BORDER_LINE_SIZE / 2);
	}

	// y2 - y ... must now be less than a half piece
	// check for equals and if not blit an adjusted half piece border pieces have
	// a two pixel repeat so we will blit one pixel over if necessary to line up
	// the art, but we'll cover-up the overlap with the corners
	if( y < y2 )
	{
		y -= ((BORDER_LINE_SIZE / 2) - (((y2 - y) + 1) & ~1));

		//Blit Half piece
		TheDisplay->drawImage( borderPieces[ BORDER_VERTICAL_LEFT_SHORT ],
													 x, y, x + size, y + halfSize );
		TheDisplay->drawImage( borderPieces[ BORDER_VERTICAL_RIGHT_SHORT ],
													 x2, y, x2 + size, y + halfSize );

	}

	// Draw Corners
	x = originalX - BORDER_CORNER_SIZE ;
	y = originalY - BORDER_CORNER_SIZE;
	TheDisplay->drawImage( borderPieces[ BORDER_CORNER_UL ],
												 x, y, x + size, y + size );
	x = maxX - 5;//BORDER_CORNER_SIZE;
	y = originalY - BORDER_CORNER_SIZE;
	TheDisplay->drawImage( borderPieces[ BORDER_CORNER_UR ],
												 x, y, x + size, y + size );
	x = originalX - BORDER_CORNER_SIZE;
	y = maxY - 5;//BORDER_CORNER_SIZE;
	TheDisplay->drawImage( borderPieces[ BORDER_CORNER_LL ],
												 x, y, x + size, y + size );
	x = maxX - 5;//BORDER_CORNER_SIZE;
	y = maxY - 5;//BORDER_CORNER_SIZE;
	TheDisplay->drawImage( borderPieces[ BORDER_CORNER_LR ],
												 x, y, x + size, y + size );

}

///////////////////////////////////////////////////////////////////////////////
// PUBLIC FUNCTIONS ///////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////

// W3DGameWindow::W3DGameWindow ===============================================
//=============================================================================
W3DGameWindow::W3DGameWindow()
{

	// override the default draw with our own default draw function for W3D
	winSetDrawFunc( TheWindowManager->getDefaultDraw() );

	m_textPos.x = m_textPos.y = 0;
	m_currTextColor = WIN_COLOR_UNDEFINED;
	m_needPolyDraw = FALSE;
	m_newTextPos = FALSE;

}

// W3DGameWindow::~W3DGameWindow ==============================================
//=============================================================================
W3DGameWindow::~W3DGameWindow()
{

}

// W3DGameWinDefaultDraw ======================================================
/** The default redraw callback.  Draws the background using either
	* the drawData or the background color unless the background color
	* is set to -1 indicating that default drawing is turned off. */
//=============================================================================
void W3DGameWinDefaultDraw( GameWindow *window, WinInstanceData *instData )
{
	Real borderWidth = 1.0f;
	ICoord2D origin;
	ICoord2D size;
	W3DGameWindow *w3dWindow = (W3DGameWindow *)window;

	/** @todo NOTE that we're making a W3DGameWindow cast here, it seems
	logical because we are in a W3D draw function so it's reasonable to assume
	that we have a W3DGameWindow.  However, we may want to revisit this
	type of casting in the future, we have the same problems with the
	ObjectModules where we cast object modules for their individual methods.
	Also note that the other W3D implementations of GUI controls are making
	a similar cast for their device implementation functions */

	// get the window position in the screen coordinates
	w3dWindow->winGetScreenPosition( &origin.x, &origin.y );

	// get size of window
	w3dWindow->winGetSize( &size.x, &size.y );

	// image drawing vs color drawing
	if( BitIsSet( window->winGetStatus(), WIN_STATUS_IMAGE ) )
	{
		const Image *image;

		// get image
		if( BitIsSet( window->winGetStatus(), WIN_STATUS_ENABLED ) == FALSE )
			image = window->winGetDisabledImage( 0 );
		else if( BitIsSet( instData->getState(), WIN_STATE_HILITED ) )
			image = window->winGetHiliteImage( 0 );
		else
			image = window->winGetEnabledImage( 0 );

		if( image && zhrIsGridFrameImage( image ) && RemasterModernMenu_On() )
		{
			// modern menus: the grid frame is drawn sharp at screen resolution in place of the stretched image
			zhrDrawGridFrameEx( origin.x + instData->m_imageOffset.x, origin.y + instData->m_imageOffset.y, size.x, size.y, 255,
				strnicmp( instData->m_decoratedNameString.str(), "MainMenu.wnd:", 13 ) == 0 );
		}
		else if( image )
		{
			ICoord2D start, end;

			start.x = origin.x + instData->m_imageOffset.x;
			start.y = origin.y + instData->m_imageOffset.y;
			end.x = start.x + size.x;
			end.y = start.y + size.y;
			TheWindowManager->winDrawImage( image, start.x, start.y, end.x, end.y );

		}

	}
	else
	{
		Color color, borderColor;

		// get colors
		if( BitIsSet( window->winGetStatus(), WIN_STATUS_ENABLED ) == FALSE )
		{

			color				= window->winGetDisabledColor( 0 );
			borderColor = window->winGetDisabledBorderColor( 0 );

		}
		else if( BitIsSet( instData->getState(), WIN_STATE_HILITED ) )
		{

			color				= window->winGetHiliteColor( 0 );
			borderColor = window->winGetHiliteBorderColor( 0 );

		}
		else
		{

			color				= window->winGetEnabledColor( 0 );
			borderColor = window->winGetEnabledBorderColor( 0 );

		}

#if defined(GENONLINE)
		// Zero Hour Remastered (modern menus): the outer panel of the LAN lobby and the LAN game setup (near-black, no frame)
		// takes the blue panel frame of the other menus in the modern shell, so it is drawn navy with corner ticks below.
		if( color != WIN_COLOR_UNDEFINED && ZhrModernLanWindow( window )
				&& instData->m_decoratedNameString.endsWithNoCase( ":GadgetParent" ) )
		{
			UnsignedByte fr, fg, fb, fa;
			GameGetColorComponents( color, &fr, &fg, &fb, &fa );
			const Bool noFrame = borderColor == WIN_COLOR_UNDEFINED || ( (UnsignedInt)borderColor >> 24 ) == 0;
			if( noFrame && fa > 0 && fr <= 12 && fg <= 12 && fb <= 28 )
				borderColor = GameMakeColor( 47, 55, 168, 255 );
		}

		// GenOnline @tweak arcticdolphin 08/11/2026 With the GO kit, a layout border in a kit or palette line colour draws at the kit line weight.
		Color kitFrameColor;
		Bool kitFrame = GadgetListBoxGetKitFrameColor( borderColor, &kitFrameColor );

#endif
		//
		// draw the border at the edges
		//
#if defined(GENONLINE)
		if( borderColor != WIN_COLOR_UNDEFINED && kitFrame == FALSE )
#else
		if( borderColor != WIN_COLOR_UNDEFINED )
#endif
			TheWindowManager->winOpenRect( borderColor, borderWidth,
																		 origin.x, origin.y,
																		 origin.x + size.x, origin.y + size.y );

#if defined(GENONLINE)
		Real fillInset = borderWidth;
		if( TheDisplay != nullptr && ( TheDisplay->getWidth() != DEFAULT_DISPLAY_WIDTH || TheDisplay->getHeight() != DEFAULT_DISPLAY_HEIGHT ) )
		{
			if( borderColor == WIN_COLOR_UNDEFINED )
			{
				fillInset = 0.0f;
			}
			else
			{
				Real red, green, blue, alpha;
				GameGetColorComponentsReal( borderColor, &red, &green, &blue, &alpha );
				if( alpha <= 0.0f )
					fillInset = 0.0f;
			}
		}

		// GenOnline @tweak arcticdolphin 10/12/2026 A layout fill in the dialog key colour takes the popup fill of the theme at its own alpha.
		if( color != WIN_COLOR_UNDEFINED && (color & 0x00FFFFFF) == (GameMakeColor( 7, 10, 24, 0 ) & 0x00FFFFFF) )
		{
			Color themed;
			if( GOUIColorFind( GOUICOLOR_POPUP_FILL, &themed ) )
				color = (themed & 0x00FFFFFF) | (color & 0xFF000000);
		}

		// Zero Hour Remastered (modern menus): in the modern shell a black panel fill inside a blue frame takes the navy of
		// the main menu panels at its own alpha.
		if( color != WIN_COLOR_UNDEFINED && ( kitFrame || borderColor != WIN_COLOR_UNDEFINED ) && ZhrModernShell() )
		{
			UnsignedByte fr, fg, fb, fa;
			GameGetColorComponents( color, &fr, &fg, &fb, &fa );
			UnsignedByte br = 0, bg = 0, bb = 0, ba = 0;
			if( borderColor != WIN_COLOR_UNDEFINED )
				GameGetColorComponents( borderColor, &br, &bg, &bb, &ba );
			const Bool blueFrame = kitFrame || ( ba > 0 && bb >= 150 && br < 160 && bg < 180 );
			if( blueFrame && fa > 0 && fr <= 12 && fg <= 12 && fb <= 28 )
				color = GameMakeColor( ZHR_COLOR_NAVY_RGB, fa );
		}

#endif
		// draw filled background
		if( color != WIN_COLOR_UNDEFINED )
#if defined(GENONLINE)
			TheWindowManager->winFillRect( color, borderWidth,
																		 origin.x + fillInset,
																		 origin.y + fillInset,
																		 origin.x + size.x - fillInset,
																		 origin.y + size.y - fillInset );

		if( kitFrame )
			GadgetListBoxDrawKitFrame( kitFrameColor, origin.x, origin.y, size.x, size.y );
#else
			TheWindowManager->winFillRect( color, borderWidth,
																		 origin.x + borderWidth,
																		 origin.y + borderWidth,
																		 origin.x + size.x - borderWidth,
																		 origin.y + size.y - borderWidth );
#endif

		// Zero Hour Remastered (modern menus): classic blue shell panel borders get light-blue corner ticks
		if( borderColor == GameMakeColor( 47, 55, 168, 255 ) && TheShell && TheShell->isShellActive() && RemasterModernMenu_On() )
			zhrDrawPanelCorners( origin.x, origin.y, size.x, size.y );
#if defined(GENONLINE)
		// ... and so do Generals Online's kit-framed panels, when they are large (at least 12% of the screen each way)
		else if( kitFrame && TheDisplay != nullptr && ZhrModernShell()
				&& size.x * 100 >= (Int)TheDisplay->getWidth() * 12 && size.y * 100 >= (Int)TheDisplay->getHeight() * 12 )
			zhrDrawPanelCorners( origin.x, origin.y, size.x, size.y );
#endif

	}

	// if we have a video buffer, draw the video buffer
	if ( instData->m_videoBuffer )
	{
		ICoord2D pos, size;
		window->winGetScreenPosition( &pos.x, &pos.y );
		window->winGetSize( &size.x, &size.y );

		TheDisplay->drawVideoBuffer( instData->m_videoBuffer, pos.x, pos.y, pos.x + size.x, pos.y + size.y );
	}

}

// W3DGameWindow::winDrawBorder ===============================================
//=============================================================================
void W3DGameWindow::winDrawBorder()
{
	Bool found = FALSE;
	Int originalX, originalY;
	Int x, y;
	Int width;
	Int i, bits;

/** @todo this WinDrawBorder is the old Nox function for drawing the borders
	* on various windows and controls.  We should derive classes of game
	* windows for the different GUI controls and move the specific pieces of
	* code that apply for those gadgets to those classes */

	// based on window class pass different regions to real draw

	winGetScreenPosition( &originalX, &originalY );

	for( i = 0; (i < (sizeof(UnsignedInt) * 8)) && (found == FALSE); i++ )
	{

		bits = (1 << i);

		if( m_instData.getStyle() & bits )
		{

			switch( m_instData.getStyle() & bits )
			{
				case GWS_CHECK_BOX:
					found = TRUE;
					break;

				case GWS_ENTRY_FIELD:
				{
//					EntryData *e = (EntryData *)m_userData;
					width = m_size.x;

					x = originalX;
					y = originalY;

					// Calculate space for Label
					if( m_instData.getTextLength() )
					{
						Int textWidth = 0;

						TheWindowManager->winGetTextSize( m_instData.getFont(),
																							m_instData.getText(),
																							&textWidth, nullptr, 0 );
						width -= textWidth + 6;
						x += textWidth + 6;

					}

/*
// Colin: The very notion of entry width makes no sense to me since
// we already have a gadget width, and the max characters for
// an entry box so I am removing this.
					// Adjust entry box if an entryWidth is provided
					if( (e->entryWidth > 0) && (width > e->entryWidth) )
					{
						width = e->entryWidth;
						x = originalX + (m_size.x - e->entryWidth);
					}
*/

					blitBorderRect( x, y, width, m_size.y );

					found = TRUE;
					break;
				}

				// Sliders may need a bar for the button
				// it is assumed that the smaller size component (width, height)
				// is the axis of the slider
				case GWS_VERT_SLIDER:
				case GWS_HORZ_SLIDER:
//					blitBorderLine( originalX, originalY, window->size.x, window->size.y );

					found = TRUE;
					break;

				case GWS_SCROLL_LISTBOX:
				{
					ListboxData *list = (ListboxData *)m_userData;
					Int sliderAdjustment = 0;
					Int labelAdjustment = 0;

					if( list->scrollBar )
					{
						GameWindow *child = list->slider->winGetChild();
						ICoord2D size;

						child->winGetSize( &size.x, &size.y );
						sliderAdjustment = size.y;

					}

					if( m_instData.getTextLength() )
						labelAdjustment = 4;

					blitBorderRect( (originalX - 3),
													(originalY - (3 + labelAdjustment)),
													(m_size.x + 3 - sliderAdjustment),
													(m_size.y + 6) );

					found = TRUE;
					break;
				}

				case GWS_RADIO_BUTTON:
				case GWS_STATIC_TEXT:
				case GWS_PROGRESS_BAR:
				case GWS_PUSH_BUTTON:
				case GWS_USER_WINDOW:
				case GWS_TAB_CONTROL:
					blitBorderRect( originalX, originalY, m_size.x, m_size.y );

					found = TRUE;
					break;

			}

		}

	}

}

// W3DGameWindow::winSetFont ==================================================
/** Set the font for a window */
//=============================================================================
void W3DGameWindow::winSetFont( GameFont *font )
{

	if (font == nullptr)
		return;

	// extending functionality
	GameWindow::winSetFont( font );

	// assign font to text renderer
	m_textRenderer.Set_Font( static_cast<FontCharsClass *>(font->fontData) );

	// this is a visual change
	m_needPolyDraw = TRUE;

}

// W3DGameWindow::winSetText ==================================================
/** Set the text for window */
//=============================================================================
Int W3DGameWindow::winSetText( UnicodeString newText )
{

	// extending functionality
	GameWindow::winSetText( newText );

	// rebuild the sentence in our text renderer
	m_textRenderer.Build_Sentence( m_instData.getText().str(),nullptr, nullptr );

	// this is a visual change
	m_needPolyDraw = TRUE;

	return WIN_ERR_OK;

}

// W3DGameWindow::winSetPosition ==============================================
/** Set window position */
//=============================================================================
Int W3DGameWindow::winSetPosition( Int x, Int y )
{
	ICoord2D prevPos;

	// get previous position
	prevPos.x = m_region.lo.x;
	prevPos.y = m_region.lo.y;

	// extending functionality
	GameWindow::winSetPosition( x, y );

	// update any text position change
	m_textPos.x += m_region.lo.x - prevPos.x;
	m_textPos.y += m_region.lo.y - prevPos.y;
	m_newTextPos = TRUE;

	return WIN_ERR_OK;

}

// W3DGameWindow::getTextSize =================================================
/** Get the size of the text in our inst data */
//=============================================================================
void W3DGameWindow::getTextSize( Int *width, Int *height )
{
	Vector2 extents = m_textRenderer.Get_Text_Extents( m_instData.getText().str() );

	if( width )
		*width = extents.X;
	if( height )
		*height = extents.Y;

}

// W3DGameWindow::getTextLoc ==================================================
// Set our text rendering location */
//=============================================================================
void W3DGameWindow::setTextLoc( Int x, Int y )
{

	if( m_textPos.x != x )
	{

		m_textPos.x = x;
		m_newTextPos = TRUE;

	}
	if( m_textPos.y != y )
	{

		m_textPos.y = y;
		m_newTextPos = TRUE;

	}

}

// W3DGameWindow::drawText ====================================================
/** Draw the text in our 2d sentence renderer */
//=============================================================================
void W3DGameWindow::drawText( Color color )
{
	Bool needDraw = FALSE;

	// if new text pos we need to redraw
	if( m_newTextPos )
	{

		m_newTextPos = FALSE;
		needDraw = TRUE;

	}

	// if color switch, set new color
	if( m_currTextColor != color )
	{

		m_currTextColor = color;
		needDraw = TRUE;

	}

	// draw the quads if needed
	if( needDraw || m_needPolyDraw )
	{
		UnsignedInt outline = TheWindowManager->winMakeColor( 0, 0, 0, 255 );

		m_textRenderer.Reset_Polys();
		m_textRenderer.Set_Location( Vector2( m_textPos.x + 1, m_textPos.y + 1 ) );
		m_textRenderer.Draw_Sentence( outline );

		m_textRenderer.Set_Location( Vector2( m_textPos.x, m_textPos.y ) );
		m_textRenderer.Draw_Sentence( m_currTextColor );

		m_needPolyDraw = FALSE;

	}

	// do the render
	m_textRenderer.Render();

}

