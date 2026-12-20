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

#ifndef HPL_ANTI_ALIASING_H
#define HPL_ANTI_ALIASING_H

#include "math/MathTypes.h"

namespace hpl {

	class iTexture;

	//-----------------------------------------

	/**
	 * What the scene was seen with, to find where things were in the last frame.
	 */
	class cAntiAliasingCamera
	{
	public:
		cMatrixf m_mtxView;
		cMatrixf m_mtxProjection;
		float mfFarPlane;
		iTexture *mpDepth;	//From the G-buffer
	};

	//-----------------------------------------

	/**
	 * Smooths jagged edges in the finished scene. Used for the edge smooth setting instead of the
	 * original effect if the backend has it.
	 */
	class iAntiAliasing
	{
	public:
		virtual ~iAntiAliasing(){}

		/**
		 * If edges are also kept steady with the help of the last frames. Needs the camera when rendering.
		 */
		virtual void SetTemporalActive(bool abX)=0;
		virtual bool IsTemporalActive()=0;

		/**
		 * Changes the colors in the texture, which must be ePixelFormat_RGBA16 with all colors 0-1 (after tone mapping).
		 */
		virtual void Render(const cVector2l& avSize, iTexture *apColor, const cAntiAliasingCamera *apCamera=NULL)=0;
	};

	//-----------------------------------------

};
#endif // HPL_ANTI_ALIASING_H
