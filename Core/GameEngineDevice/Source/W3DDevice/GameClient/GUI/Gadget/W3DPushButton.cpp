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


// FILE: W3DPushButton.cpp ////////////////////////////////////////////////////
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
// File name: W3DPushButton.cpp
//
// Created:   Colin Day, June 2001
//
// Desc:			W3D implementation for the push button control element
//
//-----------------------------------------------------------------------------
///////////////////////////////////////////////////////////////////////////////

// SYSTEM INCLUDES ////////////////////////////////////////////////////////////
#include <stdlib.h>
#include <string.h>
#include <unordered_map>
#include <windows.h>

// USER INCLUDES //////////////////////////////////////////////////////////////
#include "GameClient/Gadget.h"
#include "GameClient/GameWindowGlobal.h"
#include "GameClient/GameWindowManager.h"
#if defined(GENONLINE)
#include "GameClient/GadgetComboBox.h"
#include "GameClient/GadgetListBox.h"
#endif
#include "GameClient/GadgetPushButton.h"
#include "GameClient/Display.h"
#include "W3DDevice/GameClient/W3DGameWindow.h"
#include "W3DDevice/GameClient/W3DDisplay.h"
#include "W3DDevice/GameClient/W3DGadget.h"




// DEFINES ////////////////////////////////////////////////////////////////////

// PRIVATE TYPES //////////////////////////////////////////////////////////////

// PRIVATE DATA ///////////////////////////////////////////////////////////////

// PUBLIC DATA ////////////////////////////////////////////////////////////////

// PRIVATE PROTOTYPES /////////////////////////////////////////////////////////

void W3DGadgetPushButtonImageDrawThree(GameWindow *window, WinInstanceData *instData );
void W3DGadgetPushButtonImageDrawOne(GameWindow *window, WinInstanceData *instData );

bool RemasterModernMenu_On();	// GlobalData.cpp: Options.ini RemasterModernMenu / -remasterModernMenu on|off
// GameWindowTransitionsStyles.cpp (shared with the shell button flash transition so both draw the same shape)
Bool ZhrIsModernButtonImage( const Image *image );
void ZhrDrawThreeScaled( const Image *left, const Image *middle, const Image *right, Int x, Int y, Int w, Int h, UnsignedInt alpha );
const Image *ZhrShellImage( const char *name );	// the Modern menu pack's ZHR- twin in the modern shell, else the image itself
Real ZhrImageBorder( const Image *image );	// border rows; ZHR- art has them only in the modern shell
Bool ZhrModernShell();	// modern menu switch on and the shell up

// PRIVATE FUNCTIONS //////////////////////////////////////////////////////////

// Zero Hour Remastered (modern menus) ========================================
// Only the modern skin's button art ("ZHR-Buttons-..." images, which only windows from Window\Menus WNDs get, see
// GameWindowManagerScript.cpp parseDrawData) gets the modern drawing, so the in-game control bar buttons look exactly as
// before. Client drawing only.
//=============================================================================
namespace
{
	double zhrNowSeconds()
	{
		static LARGE_INTEGER s_freq = { 0 };
		if( s_freq.QuadPart == 0 )
			QueryPerformanceFrequency( &s_freq );
		LARGE_INTEGER now;
		QueryPerformanceCounter( &now );
		return s_freq.QuadPart ? (double)now.QuadPart / (double)s_freq.QuadPart : 0.0;
	}

	struct ZhrHoverState
	{
		float t;				// 0 = normal art, 1 = hilite art (linear, eased when drawn)
		double last;		// real time of the last draw (seconds)
	};

	// Per-window hover fade (real time, about 120 ms, not logic frames). An entry not drawn for over 0.25 s starts again from
	// the normal art, so a new button at the address of a destroyed one never inherits its hover. The table is cleared when
	// it grows large.
	float zhrHoverAmount( const GameWindow *window, bool hilited )
	{
		static std::unordered_map<const GameWindow *, ZhrHoverState> s_hover;
		const double now = zhrNowSeconds();
		std::unordered_map<const GameWindow *, ZhrHoverState>::iterator it = s_hover.find( window );
		if( it == s_hover.end() )
		{
			if( s_hover.size() > 512 )
				s_hover.clear();
			ZhrHoverState fresh;
			fresh.t = 0.0f;
			fresh.last = now;
			it = s_hover.insert( std::make_pair( window, fresh ) ).first;
		}
		ZhrHoverState &state = it->second;
		double dt = now - state.last;
		if( dt > 0.25 )
		{
			state.t = 0.0f;	// stale (window not drawn for a while, or a destroyed window's address reused)
			dt = 0.0;
		}
		if( dt < 0.0 )
			dt = 0.0;
		if( dt > 0.1 )
			dt = 0.1;
		state.last = now;
		const float step = (float)( dt / 0.12 );
		if( hilited )
			state.t = ( state.t + step > 1.0f ) ? 1.0f : state.t + step;
		else
			state.t = ( state.t - step < 0.0f ) ? 0.0f : state.t - step;
		const float t = state.t;
		return t * t * ( 3.0f - 2.0f * t );	// smoothstep ease
	}

	Color zhrLerpColor( Color a, Color b, float t )
	{
		if( a == WIN_COLOR_UNDEFINED || b == WIN_COLOR_UNDEFINED )
			return t < 0.5f ? a : b;
		UnsignedInt ua = (UnsignedInt)a, ub = (UnsignedInt)b, out = 0;
		for( int shift = 0; shift < 32; shift += 8 )
		{
			const int ca = (int)( ( ua >> shift ) & 0xFF );
			const int cb = (int)( ( ub >> shift ) & 0xFF );
			const int c = ca + (int)( ( cb - ca ) * t + ( cb >= ca ? 0.5f : -0.5f ) );
			out |= (UnsignedInt)( c & 0xFF ) << shift;
		}
		return (Color)out;
	}

}

#if defined(GENONLINE)
// GenOnline @tweak arcticdolphin 28/11/2026 A chosen check like button whose chosen art is the open tab art is an open tab.
static Bool isOpenKitTab( GameWindow *window, WinInstanceData *instData )
{
	if( BitIsSet( window->winGetStatus(), WIN_STATUS_CHECK_LIKE ) == FALSE || BitIsSet( instData->getState(), WIN_STATE_SELECTED ) == FALSE )
		return FALSE;

	const Image *chosen = GadgetButtonGetHiliteSelectedImage( window );
	// Zero Hour Remastered (modern menus): the open tab art may be the Modern menu pack's twin
	return chosen != nullptr && ( chosen == TheMappedImageCollection->findImageByName( "RadioButtonHilightedLeft" )
		|| chosen == TheMappedImageCollection->findImageByName( "ZHR-RadioButtonHilightedLeft" ) );
}

#endif
// drawButtonText =============================================================
/** Draw button text to the screen */
//=============================================================================
static void drawButtonText( GameWindow *window, WinInstanceData *instData, float hoverMix = -1.0f, Int yNudge = 0 )
{
	ICoord2D origin, size, textPos;
	Int width, height;
	Color textColor, dropColor;
	DisplayString *text = instData->getTextDisplayString();

	// sanity
	if( text == nullptr || text->getTextLength() == 0 )
		return;

	// get window position and size
	window->winGetScreenPosition( &origin.x, &origin.y );
	window->winGetSize( &size.x, &size.y );

	// set whether or not we center the wrapped text
	text->setWordWrapCentered( BitIsSet( instData->getStatus(), WIN_STATUS_WRAP_CENTERED ));
	text->setWordWrap(size.x);
	// get the right text color
	if( BitIsSet( window->winGetStatus(), WIN_STATUS_ENABLED ) == FALSE )
	{
		textColor = window->winGetDisabledTextColor();
		dropColor = window->winGetDisabledTextBorderColor();
		// modern menus: a disabled Command Tech button of a Generals Online menu shows its label in a readable grey over the
		// scene (the main menu keeps its own colours)
		if( ZhrModernShell() && ZhrIsModernButtonImage( GadgetButtonGetLeftDisabledImage( window ) )
				&& strnicmp( instData->m_decoratedNameString.str(), "MainMenu.wnd:", 13 ) != 0 )
		{
			textColor = GameMakeColor( 140, 152, 170, 255 );
			dropColor = GameMakeColor( 0, 0, 0, 255 );
		}
	}
	else if( hoverMix >= 0.0f )
	{
		// modern menus: the text colour fades with the hover art
		textColor = zhrLerpColor( window->winGetEnabledTextColor(), window->winGetHiliteTextColor(), hoverMix );
		dropColor = zhrLerpColor( window->winGetEnabledTextBorderColor(), window->winGetHiliteTextBorderColor(), hoverMix );
	}
#if defined(GENONLINE)
	// GenOnline @tweak arcticdolphin 28/11/2026 A chosen check like button that draws the open tab art keeps its text colour under the mouse, like an open tab.
	else if( BitIsSet( instData->getState(), WIN_STATE_HILITED ) && isOpenKitTab( window, instData ) == FALSE )
#else
	else if( BitIsSet( instData->getState(), WIN_STATE_HILITED ) )
#endif
	{
		textColor = window->winGetHiliteTextColor();
		dropColor = window->winGetHiliteTextBorderColor();
	}
	else
	{
		textColor = window->winGetEnabledTextColor();
		dropColor = window->winGetEnabledTextBorderColor();
	}

	// set our font to that of our parent if not the same
	if( text->getFont() != window->winGetFont() )
		text->setFont( window->winGetFont() );

	// get text size
	text->getSize( &width, &height );

	// where to draw
	if( BitIsSet( window->winGetStatus(), WIN_STATUS_SHORTCUT_BUTTON ) )
	{
		// Oh god... this is a total hack for shortcut buttons to handle rendering text top left corner...
#if defined(GENONLINE)
		// GenOnline @tweak arcticdolphin 08/11/2026 The text margin scales with the screen height.
		textPos.x = origin.x + GameWindowManager::winScaleLayoutSize( 2 );
#else
		textPos.x = origin.x + 2;
#endif
		textPos.y = origin.y + 0;
	}
	else
	{
		textPos.x = origin.x + (size.x / 2) - (width / 2);
		textPos.y = origin.y + (size.y / 2) - (height / 2) + yNudge;
	}

	// draw it
	text->draw( textPos.x, textPos.y, textColor, dropColor );

}

///////////////////////////////////////////////////////////////////////////////
// PUBLIC FUNCTIONS ///////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////

// W3DGadgetPushButtonDraw ====================================================
/** Draw colored pushbutton using standard graphics */
//=============================================================================
void W3DGadgetPushButtonDraw( GameWindow *window, WinInstanceData *instData )
{
	Color color, border;
	ICoord2D origin, size, start, end;

	// get window position and size
	window->winGetScreenPosition( &origin.x, &origin.y );
	window->winGetSize( &size.x, &size.y );

	//
	// get pointer to image we want to draw depending on our state,
	// see GadgetPushButton.h for info
	//
	if( BitIsSet( window->winGetStatus(), WIN_STATUS_ENABLED ) == FALSE )
	{

		if( BitIsSet( instData->getState(), WIN_STATE_SELECTED ) )
		{
			color			= GadgetButtonGetDisabledSelectedColor( window );
			border		= GadgetButtonGetDisabledSelectedBorderColor( window );
		}
		else
		{
			color			= GadgetButtonGetDisabledColor( window );
			border		= GadgetButtonGetDisabledBorderColor( window );
		}

	}
	else if( BitIsSet( instData->getState(), WIN_STATE_HILITED ) )
	{

		if( BitIsSet( instData->getState(), WIN_STATE_SELECTED ) )
		{
			color			= GadgetButtonGetHiliteSelectedColor( window );
			border		= GadgetButtonGetHiliteSelectedBorderColor( window );
		}
		else
		{
			color			= GadgetButtonGetHiliteColor( window );
			border		= GadgetButtonGetHiliteBorderColor( window );
		}

	}
	else
	{

		if( BitIsSet( instData->getState(), WIN_STATE_SELECTED ) )
		{
			color			= GadgetButtonGetEnabledSelectedColor( window );
			border		= GadgetButtonGetEnabledSelectedBorderColor( window );
		}
		else
		{
			color			= GadgetButtonGetEnabledColor( window );
			border		= GadgetButtonGetEnabledBorderColor( window );
		}

	}

	// compute draw position
	start.x = origin.x;
	start.y = origin.y;
	end.x = start.x + size.x;
	end.y = start.y + size.y;

	// box and border
	if( border != WIN_COLOR_UNDEFINED )
	{

		TheWindowManager->winOpenRect( border, WIN_DRAW_LINE_WIDTH,
																	 start.x, start.y, end.x, end.y );

	}

	if( color != WIN_COLOR_UNDEFINED )
	{

		// draw inside border
		start.x++;
		start.y++;
		end.x--;
		end.y--;
		TheWindowManager->winFillRect( color, WIN_DRAW_LINE_WIDTH,
																	 start.x, start.y, end.x, end.y );

	}

	// draw the button text
	if( instData->getTextLength() )
		drawButtonText( window, instData );

	// if we have a video buffer, draw the video buffer
	if ( instData->m_videoBuffer )
	{
		TheDisplay->drawVideoBuffer( instData->m_videoBuffer, origin.x, origin.y, origin.x + size.x, origin.y + size.y );
	}

	PushButtonData *pData = (PushButtonData *)window->winGetUserData();
	if( pData )
	{
		if( pData->overlayImage )
		{
			//Render the overlay image now.
			TheDisplay->drawImage( pData->overlayImage, origin.x, origin.y, origin.x + size.x, origin.y + size.y );
		}

		if( pData->drawClock )
		{
			if( pData->drawClock == NORMAL_CLOCK )
			{
				TheDisplay->drawRectClock(origin.x, origin.y, size.x, size.y, pData->percentClock,pData->colorClock);
			}
			else if( pData->drawClock == INVERSE_CLOCK )
			{
				TheDisplay->drawRemainingRectClock( origin.x, origin.y, size.x, size.y, pData->percentClock,pData->colorClock );
			}
			pData->drawClock = NO_CLOCK;
			window->winSetUserData(pData);
		}

		if( pData->drawBorder && pData->colorBorder != GAME_COLOR_UNDEFINED )
		{
			TheDisplay->drawOpenRect(origin.x -1, origin.y - 1, size.x + 2, size.y + 2,1 , pData->colorBorder);
		}
	}

}




// W3DGadgetPushButtonImageDraw ===============================================
/** Draw pushbutton with user supplied images */
//=============================================================================
void W3DGadgetPushButtonImageDraw( GameWindow *window,
																	 WinInstanceData *instData )
{
	// if we return nullptr then we'll call the one picture drawing code, if we return a value
	// then we'll call the 3 picture drawing code
	if( GadgetButtonGetMiddleEnabledImage( window ) )
	{
		if( BitIsSet( instData->getState(), WIN_STATUS_USE_OVERLAY_STATES ) )
		{
			ICoord2D size, start;
			// get window position
			window->winGetScreenPosition( &start.x, &start.y );
			window->winGetSize( &size.x, &size.y );
			// offset position by image offset
			start.x += instData->m_imageOffset.x;
			start.y += instData->m_imageOffset.y;

			DEBUG_CRASH( ("Button at %d,%d is attempting to render with W3DGadgetPushButtonImageDrawThree(), but is using overlay states! Forcing the code to use W3DGadgetPushButtonImageDrawOne() instead.", start.x, start.y ) );
			W3DGadgetPushButtonImageDrawOne( window, instData );
		}
		else
		{
			W3DGadgetPushButtonImageDrawThree( window, instData );
		}
	}
	else
	{
		W3DGadgetPushButtonImageDrawOne( window, instData );
	}
}

#if defined(GENONLINE)
//=============================================================================
// GenOnline @feature arcticdolphin 08/11/2026 Draw list scroll arrows as kit chevrons when the GO kit scroll images exist.
void W3DGadgetPushButtonKitScrollArrowDraw( GameWindow *window,
																						WinInstanceData *instData )
{
	// the list box owns its up and down buttons
	GameWindow *listbox = window->winGetParent();
	KitScrollImage arrow = KIT_SCROLL_UP;
	if( listbox && GadgetListBoxGetDownButton( listbox ) == window )
		arrow = KIT_SCROLL_DOWN;

	// GenOnline @tweak arcticdolphin 08/12/2026 The arrow sits in a square cell that shows the button state.
	Int stateIndex = 0;
	if( BitIsSet( window->winGetStatus(), WIN_STATUS_ENABLED ) == FALSE ||
			( listbox && GadgetListBoxKitScrollHasTravel( GadgetListBoxGetSlider( listbox ) ) == FALSE ) )
		stateIndex = 3;
	else if( BitIsSet( instData->getState(), WIN_STATE_SELECTED ) )
		stateIndex = 2;
	else if( BitIsSet( instData->getState(), WIN_STATE_HILITED ) )
		stateIndex = 1;
	arrow = (KitScrollImage)(arrow + stateIndex);

	const Image *image = GadgetListBoxGetKitScrollImage( arrow );
	const Image *cell = GadgetListBoxGetKitScrollImage( (KitScrollImage)(KIT_SCROLL_CELL + stateIndex) );
	if( image == nullptr || cell == nullptr )
	{
		W3DGadgetPushButtonImageDraw( window, instData );
		return;
	}

	ICoord2D start, size;
	window->winGetScreenPosition( &start.x, &start.y );
	window->winGetSize( &size.x, &size.y );

	Int cellX, cellSide;
	GadgetListBoxGetKitScrollSpan( KIT_SCROLL_SPAN_CONTENT, start.x, size.x, &cellX, &cellSide );
	if( cellSide > size.y )
		cellSide = size.y;
	// GenOnline @tweak arcticdolphin 09/12/2026 The cell sits on the thumb side of its button, so the free rows face the list frame.
	Int cellY = start.y;
	if( arrow < KIT_SCROLL_DOWN )
		cellY += size.y - cellSide;
	TheWindowManager->winDrawImage( cell, cellX, cellY, cellX + cellSide, cellY + cellSide );

	// GenOnline @bugfix arcticdolphin 08/11/2026 The chevron centres on the column line the scroll thumb shares.
	Int chevronX, chevronWidth;
	GadgetListBoxGetKitScrollSpan( KIT_SCROLL_SPAN_CHEVRON, start.x, size.x, &chevronX, &chevronWidth );
	Int chevronHeight = chevronWidth;
	if( image->getImageWidth() > 0 )
		chevronHeight = (image->getImageHeight() * chevronWidth + image->getImageWidth() / 2) / image->getImageWidth();
	if( chevronHeight > size.y )
		chevronHeight = size.y;
	Int chevronY = cellY + (cellSide - chevronHeight) / 2;
	TheWindowManager->winDrawImage( image, chevronX, chevronY, chevronX + chevronWidth, chevronY + chevronHeight );
}

#endif
void W3DGadgetPushButtonImageDrawOne( GameWindow *window,
																	 WinInstanceData *instData )
{
	const Image *image = nullptr;
	ICoord2D size, start, end;

	//
	// get pointer to image we want to draw depending on our state,
	// see GadgetPushButton.h for info
	//
	image = GadgetButtonGetEnabledImage( window );

	if( !BitIsSet( window->winGetStatus(), WIN_STATUS_USE_OVERLAY_STATES ) )
	{
		//Certain buttons have the option to specify specific images for
		//altered states. If they do, then we won't render the auto-overlay versions.
		if( BitIsSet( window->winGetStatus(), WIN_STATUS_ENABLED ) == FALSE )
		{

			if( BitIsSet( instData->getState(), WIN_STATE_SELECTED ) )
				image			= GadgetButtonGetDisabledSelectedImage( window );
			else
				image			= GadgetButtonGetDisabledImage( window );

		}
		else if( BitIsSet( instData->getState(), WIN_STATE_HILITED ) )
		{

			if( BitIsSet( instData->getState(), WIN_STATE_SELECTED ) )
				image			= GadgetButtonGetHiliteSelectedImage( window );
			else
				image			= GadgetButtonGetHiliteImage( window );

		}
		else
		{

			if( BitIsSet( instData->getState(), WIN_STATE_SELECTED ) )
				image			= GadgetButtonGetHiliteSelectedImage( window );
		}
#if defined(GENONLINE)

		// GenOnline @tweak arcticdolphin 08/11/2026 A kit combo arrow lights with its whole field, never on its own.
		GameWindow *combo = window->winGetParent();
		if( GadgetComboBoxIsKitField( combo ) && GadgetComboBoxGetDropDownButton( combo ) == window )
		{
			const Bool enabled = BitIsSet( window->winGetStatus(), WIN_STATUS_ENABLED );
			const Bool lit = enabled && GadgetComboBoxIsKitFieldLit( combo );
			if( enabled )
			{
				if( lit && GadgetButtonGetHiliteImage( window ) != nullptr )
					image = GadgetButtonGetHiliteImage( window );
				else
					image = GadgetButtonGetEnabledImage( window );
			}
			// GenOnline @tweak arcticdolphin 09/12/2026 A kit drop-down arrow takes the ComboFieldArrow art of its state, which closes the field edge.
			const Image *kitArrow = ZhrShellImage( !enabled ? "ComboFieldArrowDisabled" : lit ? "ComboFieldArrowHilite" : "ComboFieldArrowEnabled" );
			// GenOnline @tweak arcticdolphin 11/12/2026 The arrow of a combo that is typed in takes the TextEntryArrow art of its field state, so field and arrow read as one text field.
			if( ( (ComboBoxData *)combo->winGetUserData() )->isEditable )
			{
				GameWindow *editBox = GadgetComboBoxGetEditBox( combo );
				const Bool focused = editBox == TheWindowManager->winGetFocus() || combo == TheWindowManager->winGetFocus();
				const Image *fieldArrow = ZhrShellImage( !enabled ? "TextEntryArrowDisabled"
					: focused ? "TextEntryArrowFocus" : lit ? "TextEntryArrowHilite" : "TextEntryArrowEnabled" );
				if( fieldArrow != nullptr )
					kitArrow = fieldArrow;
			}
			if( kitArrow != nullptr )
				image = kitArrow;
		}
#endif
	}


	// draw the image
	if( image )
	{

		// get window position
		window->winGetScreenPosition( &start.x, &start.y );
		window->winGetSize( &size.x, &size.y );


		// offset position by image offset
		start.x += instData->m_imageOffset.x;
		start.y += instData->m_imageOffset.y;

		// find end point
		end.x = start.x + size.x;
		end.y = start.y + size.y;

		Display::DrawImageMode	drawMode=Display::DRAW_IMAGE_ALPHA;
		Int colorMultiplier = 0xffffffff;

		if(BitIsSet( window->winGetStatus(), WIN_STATUS_USE_OVERLAY_STATES ) )
		{
			//we're using a new drawing system which does "grayscale" disabled buttons using original color artwork.
			if( !BitIsSet( window->winGetStatus(), WIN_STATUS_ENABLED ) )
			{
				if( !BitIsSet( window->winGetStatus(), WIN_STATUS_NOT_READY ) )
				{
					//The button is disabled -- but if the button isn't "ready", we don't want to do this because
					//we want to show the button in color with just the clock overlay.
					if( !BitIsSet( window->winGetStatus(), WIN_STATUS_ALWAYS_COLOR ) )
					{
						drawMode=Display::DRAW_IMAGE_GRAYSCALE;
					}
					else
					{
						colorMultiplier = 0xff909090; //RGB values are 144/255 (90) -- Alpha is opaque (ff) --> ff909090;
					}
				}
			}
		}
#if defined(GENONLINE)
		// GenOnline @tweak arcticdolphin 08/11/2026 Kit symbol and arrow images keep their border at the kit line weight.
		if( ZhrImageBorder( image ) > 0.0f && drawMode == Display::DRAW_IMAGE_ALPHA && colorMultiplier == (Int)0xffffffff )
			TheWindowManager->winDrawImage( image, start.x, start.y, end.x, end.y );
		else
			TheDisplay->drawImage( image, start.x, start.y, end.x, end.y, colorMultiplier, drawMode );
#else
		TheDisplay->drawImage( image, start.x, start.y, end.x, end.y, colorMultiplier, drawMode );
#endif
	}

	// draw the button text
	if( instData->getTextLength() )
		drawButtonText( window, instData );

	// get window position
	window->winGetScreenPosition( &start.x, &start.y );
	window->winGetSize( &size.x, &size.y );


	// if we have a video buffer, draw the video buffer
	if ( instData->m_videoBuffer )
	{
		TheDisplay->drawVideoBuffer( instData->m_videoBuffer, start.x, start.y, start.x + size.x, start.y + size.y );
	}
	PushButtonData *pData = (PushButtonData *)window->winGetUserData();

	if( pData )
	{
		if( pData->overlayImage )
		{
			//Render the overlay image now.
			TheDisplay->drawImage( pData->overlayImage, start.x, start.y, start.x + size.x, start.y + size.y );
		}

		if( pData->drawClock )
		{
			if( pData->drawClock == NORMAL_CLOCK )
			{
				TheDisplay->drawRectClock(start.x, start.y, size.x, size.y, pData->percentClock,pData->colorClock);
			}
			else if( pData->drawClock == INVERSE_CLOCK )
			{
				TheDisplay->drawRemainingRectClock( start.x, start.y, size.x, size.y, pData->percentClock,pData->colorClock );
			}
			pData->drawClock = NO_CLOCK;
			window->winSetUserData(pData);
		}

		if( pData->drawBorder && pData->colorBorder != GAME_COLOR_UNDEFINED )
		{

			TheDisplay->drawOpenRect(start.x - 1, start.y - 1, size.x + 2, size.y + 2, 1, pData->colorBorder);

		}
	}

	//Now render overlays that pertain to the correct state.

	if( BitIsSet( window->winGetStatus(), WIN_STATUS_FLASHING ) )
	{
		//Handle cameo flashing (let the flashing stack with overlay states)
		static const Image *hilitedOverlayIcon = TheMappedImageCollection->findImageByName( "Cameo_push" );
		TheDisplay->drawImage( hilitedOverlayIcon, start.x, start.y, start.x + size.x, start.y + size.y );
	}

	if( BitIsSet( window->winGetStatus(), WIN_STATUS_USE_OVERLAY_STATES ) )
	{
		image = nullptr;
		static const Image *pushedOverlayIcon	= TheMappedImageCollection->findImageByName( "Cameo_push" );
		static const Image *hilitedOverlayIcon = TheMappedImageCollection->findImageByName( "Cameo_hilited" );
		if( pushedOverlayIcon && hilitedOverlayIcon )
		{
			if(BitIsSet(window->winGetStatus(), WIN_STATUS_ENABLED))
			{
				if (BitIsSet( instData->getState(), WIN_STATE_HILITED ))
				{
					if( BitIsSet( instData->getState(), WIN_STATE_SELECTED ) )
					{
						//The button is hilited and pushed
						TheDisplay->drawImage( pushedOverlayIcon, start.x, start.y, start.x + size.x, start.y + size.y );
					}
					else
					{
						//The button is hilited
						TheDisplay->drawImage( hilitedOverlayIcon, start.x, start.y, start.x + size.x, start.y + size.y );
					}
				}
  			else if( BitIsSet( instData->getState(), WIN_STATE_SELECTED ) )
 				{
 					//The button appears to be pushed -- CHECK_LIKE buttons that are on.
 					TheDisplay->drawImage( pushedOverlayIcon, start.x, start.y, start.x + size.x, start.y + size.y );
  			}
			}
		}
	}
}


void W3DGadgetPushButtonImageDrawThree(GameWindow *window, WinInstanceData *instData )
{

	const Image *leftImage, *rightImage, *centerImage;
#if defined(GENONLINE)
	ICoord2D origin, size, start;
#else
	ICoord2D origin, size, start, end;
#endif
	Int xOffset, yOffset;
#if !defined(GENONLINE)
	Int i;
#endif

	// get screen position and size
	window->winGetScreenPosition( &origin.x, &origin.y );
	window->winGetSize( &size.x, &size.y );

	// get image offset
	xOffset = instData->m_imageOffset.x;
	yOffset = instData->m_imageOffset.y;


	//
	// get pointer to image we want to draw depending on our state,
	// see GadgetPushButton.h for info
	//
	if( BitIsSet( window->winGetStatus(), WIN_STATUS_ENABLED ) == FALSE )
	{

		if( BitIsSet( instData->getState(), WIN_STATE_SELECTED ) )
		{
			leftImage					= GadgetButtonGetLeftDisabledSelectedImage( window );
			rightImage				= GadgetButtonGetRightDisabledSelectedImage( window );
			centerImage				= GadgetButtonGetMiddleDisabledSelectedImage( window );
		}
		else
		{

			leftImage					= GadgetButtonGetLeftDisabledImage( window );
			rightImage				= GadgetButtonGetRightDisabledImage( window );
			centerImage				= GadgetButtonGetMiddleDisabledImage( window );

		}

	}
	else if( BitIsSet( instData->getState(), WIN_STATE_HILITED ) )
	{

		if( BitIsSet( instData->getState(), WIN_STATE_SELECTED ) )
		{
			leftImage					= GadgetButtonGetLeftHiliteSelectedImage( window );
			rightImage				= GadgetButtonGetRightHiliteSelectedImage( window );
			centerImage				= GadgetButtonGetMiddleHiliteSelectedImage( window );
		}
		else
		{

			leftImage					= GadgetButtonGetLeftHiliteImage( window );
			rightImage				= GadgetButtonGetRightHiliteImage( window );
			centerImage				= GadgetButtonGetMiddleHiliteImage( window );

		}

	}
	else
	{

		if( BitIsSet( instData->getState(), WIN_STATE_SELECTED ) )
		{
			leftImage					= GadgetButtonGetLeftEnabledSelectedImage( window );
			rightImage				= GadgetButtonGetRightEnabledSelectedImage( window );
			centerImage				= GadgetButtonGetMiddleEnabledSelectedImage( window );
		}
		else
		{

			leftImage					= GadgetButtonGetLeftEnabledImage( window );
			rightImage				= GadgetButtonGetRightEnabledImage( window );
			centerImage				= GadgetButtonGetMiddleEnabledImage( window );

		}

	}

	// sanity, we need to have these images to make it look right
	if( leftImage == nullptr || rightImage == nullptr ||
			centerImage == nullptr )
		return;

	// Zero Hour Remastered (modern menus): shell buttons ("Buttons-..." art) keep their proportions and fade on hover
	if( ZhrIsModernButtonImage( leftImage ) )
	{
		const Int x = origin.x + xOffset;
		const Int y = origin.y + yOffset;
		const Bool enabled = BitIsSet( window->winGetStatus(), WIN_STATUS_ENABLED );
		const Bool selected = BitIsSet( instData->getState(), WIN_STATE_SELECTED );
		const Bool hilited = BitIsSet( instData->getState(), WIN_STATE_HILITED );
		float hoverMix = -1.0f;
		Int yNudge = 0;

		if( enabled && !selected )
		{
			const Image *nL = GadgetButtonGetLeftEnabledImage( window );
			const Image *nM = GadgetButtonGetMiddleEnabledImage( window );
			const Image *nR = GadgetButtonGetRightEnabledImage( window );
			const Image *hL = GadgetButtonGetLeftHiliteImage( window );
			const Image *hM = GadgetButtonGetMiddleHiliteImage( window );
			const Image *hR = GadgetButtonGetRightHiliteImage( window );
			hoverMix = zhrHoverAmount( window, hilited != FALSE );
			if( nL && nM && nR && hL && hM && hR )
			{
				// cross-fade normal -> hilite art: the normal art stays at full strength under the hilite art until halfway and
				// only then fades out, so the translucent plates never get more see-through mid-fade; at the end only the
				// hilite art shows
				const UnsignedInt hiA = (UnsignedInt)( hoverMix * 255.0f + 0.5f );
				const UnsignedInt loA = hoverMix <= 0.5f ? 255 : (UnsignedInt)( ( 1.0f - hoverMix ) * 2.0f * 255.0f + 0.5f );
				if( loA > 0 )
					ZhrDrawThreeScaled( nL, nM, nR, x, y, size.x, size.y, loA );
				if( hiA > 0 )
					ZhrDrawThreeScaled( hL, hM, hR, x, y, size.x, size.y, hiA );
			}
			else
			{
				ZhrDrawThreeScaled( leftImage, centerImage, rightImage, x, y, size.x, size.y, 255 );
				hoverMix = -1.0f;
			}
		}
		else
		{
			if( enabled )
			{
				zhrHoverAmount( window, hilited != FALSE );	// keep the fade state current while pressed
				yNudge = size.y >= 50 ? size.y / 50 : 1;	// pressed: text sinks a pixel (inset look)
			}
			ZhrDrawThreeScaled( leftImage, centerImage, rightImage, x, y, size.x, size.y, 255 );
			// the faint disabled plate is drawn twice in Generals Online's menus so it still reads as a button over a bright scene
			if( !enabled && ZhrModernShell() && strnicmp( instData->m_decoratedNameString.str(), "MainMenu.wnd:", 13 ) != 0 )
				ZhrDrawThreeScaled( leftImage, centerImage, rightImage, x, y, size.x, size.y, 255 );
		}

		if( instData->getTextLength() )
			drawButtonText( window, instData, hoverMix, yNudge );
	}
	else
	{
#if defined(GENONLINE)
	TheWindowManager->winDrawThreePieceImage( leftImage, centerImage, nullptr, rightImage,
																						 origin.x + xOffset, origin.y + yOffset, size.x, size.y );
#else
	// get image sizes for the ends
	ICoord2D leftSize, rightSize;
	leftSize.x = leftImage->getImageWidth();
	leftSize.y = leftImage->getImageHeight();
	rightSize.x = rightImage->getImageWidth();
	rightSize.y = rightImage->getImageHeight();

	// get two key points used in the end drawing
	ICoord2D leftEnd, rightStart;
	leftEnd.x = origin.x + leftSize.x + xOffset;
	leftEnd.y = origin.y + size.y + yOffset;
	rightStart.x = origin.x + size.x - rightSize.x + xOffset;
	rightStart.y = origin.y + yOffset;

	// draw the center repeating bar
	Int centerWidth, pieces;

	// get width we have to draw our repeating center in
	centerWidth = rightStart.x - leftEnd.x;

	if( centerWidth <= 0)
	{
		// draw left end
		start.x = origin.x + xOffset;
		start.y = origin.y + yOffset;
		end.y = leftEnd.y;
		end.x = origin.x + xOffset + size.x/2;
		TheWindowManager->winDrawImage(leftImage, start.x, start.y, end.x, end.y);

		// draw right end
		start.y = rightStart.y;
		start.x = end.x;
		end.x = origin.x + size.x;
		end.y = start.y + size.y;
		TheWindowManager->winDrawImage(rightImage, start.x, start.y, end.x, end.y);
	}
	else
	{

		// how many whole repeating pieces will fit in that width
		pieces = centerWidth / centerImage->getImageWidth();

		// draw the pieces
		start.x = leftEnd.x;
		start.y = origin.y + yOffset;
		end.y = start.y + size.y + yOffset; //centerImage->getImageHeight() + yOffset;
		for( i = 0; i < pieces; i++ )
		{

			end.x = start.x + centerImage->getImageWidth();
			TheWindowManager->winDrawImage( centerImage,
																			start.x, start.y,
																			end.x, end.y );
			start.x += centerImage->getImageWidth();

		}

		// we will draw the image but clip the parts we don't want to show
		IRegion2D reg;
		reg.lo.x = start.x;
		reg.lo.y = start.y;
		reg.hi.x = rightStart.x;
		reg.hi.y = end.y;
		centerWidth = rightStart.x - start.x;
		if( centerWidth > 0)
		{
			TheDisplay->setClipRegion(&reg);
			end.x = start.x + centerImage->getImageWidth();
			TheWindowManager->winDrawImage( centerImage,
																			start.x, start.y,
																			end.x, end.y );
			TheDisplay->enableClipping(FALSE);
		}

		// draw left end
		start.x = origin.x + xOffset;
		start.y = origin.y + yOffset;
		end = leftEnd;
		TheWindowManager->winDrawImage(leftImage, start.x, start.y, end.x, end.y);

		// draw right end
		start = rightStart;
		end.x = start.x + rightSize.x;
		end.y = start.y + size.y;
		TheWindowManager->winDrawImage(rightImage, start.x, start.y, end.x, end.y);
	}
#endif

	// draw the button text
	if( instData->getTextLength() )
		drawButtonText( window, instData );

	}	// classic (not modern-menu) drawing

	// get window position
	window->winGetScreenPosition( &start.x, &start.y );
	window->winGetSize( &size.x, &size.y );


	// if we have a video buffer, draw the video buffer
	if ( instData->m_videoBuffer )
	{
		TheDisplay->drawVideoBuffer( instData->m_videoBuffer, start.x, start.y, start.x + size.x, start.y + size.y );
	}
	PushButtonData *pData = (PushButtonData *)window->winGetUserData();

	if( pData )
	{
		if( pData->overlayImage )
		{
			//Render the overlay image now.
			TheDisplay->drawImage( pData->overlayImage, origin.x, origin.y, origin.x + size.x, origin.y + size.y );
		}

		if( pData->drawClock )
		{
			if( pData->drawClock == NORMAL_CLOCK )
			{
				TheDisplay->drawRectClock(start.x, start.y, size.x, size.y, pData->percentClock,pData->colorClock);
			}
			else if( pData->drawClock == INVERSE_CLOCK )
			{
				TheDisplay->drawRemainingRectClock( start.x, start.y, size.x, size.y, pData->percentClock,pData->colorClock );
			}
			pData->drawClock = NO_CLOCK;
			window->winSetUserData(pData);
		}

		if( pData->drawBorder && pData->colorBorder != GAME_COLOR_UNDEFINED )
		{
			TheDisplay->drawOpenRect(start.x - 1, start.y - 1, size.x + 2, size.y + 2, 1, pData->colorBorder);
		}
	}
}
