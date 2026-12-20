/*
 * Copyright © 2009-2020 Frictional Games
 *
 * This file is part of Amnesia: The Dark Descent.
 *
 * Amnesia: The Dark Descent is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.

 * Amnesia: The Dark Descent is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with Amnesia: The Dark Descent.  If not, see <https://www.gnu.org/licenses/>.
 */

#ifndef HPL_TONE_MAPPING_H
#define HPL_TONE_MAPPING_H

#include "math/MathTypes.h"

namespace hpl {

	class iTexture;

	//-----------------------------------------

	/**
	 * Brings light that is brighter than white back into the range of the screen. Backends that have it
	 * can draw the scene to a float texture, the others cut off everything above white.
	 */
	class iToneMapping
	{
	public:
		virtual ~iToneMapping(){}

		/**
		 * If not active, everything above white is cut off like in the original game.
		 */
		virtual void SetActive(bool abX)=0;
		virtual bool IsActive()=0;

		/**
		 * How bright the brightest light gets, 0.5-1 where 1 is the white of the screen. Dark colors are not changed by it.
		 */
		virtual void SetMaxBrightness(float afX)=0;

		/**
		 * Changes the colors in the texture, which must be ePixelFormat_RGBA16. After this they are all 0-1.
		 */
		virtual void Render(const cVector2l& avSize, iTexture *apColor)=0;
	};

	//-----------------------------------------

};
#endif // HPL_TONE_MAPPING_H
