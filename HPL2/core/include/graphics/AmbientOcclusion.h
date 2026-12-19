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

#ifndef HPL_AMBIENT_OCCLUSION_H
#define HPL_AMBIENT_OCCLUSION_H

#include "math/MathTypes.h"

namespace hpl {

	class iTexture;

	//-----------------------------------------

	class cAmbientOcclusionSettings
	{
	public:
		cAmbientOcclusionSettings() : mlSamples(8), mlSizeDiv(2), mfRadiusMul(0.2f), mfRadiusMin(0.015f), mfRadiusMax(0.13f), mfDepthDiffMul(1.5f) {}

		int mlSamples;			//Depth samples per pixel, 4-32
		int mlSizeDiv;			//2 = half the resolution of the screen

		float mfRadiusMul;		//Radius at a distance of 1 meter. All are in parts of the screen height
		float mfRadiusMin;
		float mfRadiusMax;
		float mfDepthDiffMul;	//How fast it gets dark with the distance to what is in front
	};

	//-----------------------------------------

	/**
	 * Darkens corners and creases. Implemented by the backends that have their own version,
	 * the others use the SSAO shaders of the game.
	 */
	class iAmbientOcclusion
	{
	public:
		virtual ~iAmbientOcclusion(){}

		/**
		 * Multiplies the color in the G-buffer with the occlusion. Only the part of the G-buffer inside the size is used.
		 */
		virtual void Render(const cAmbientOcclusionSettings& aSettings, const cMatrixf& a_mtxProjection, float afFarPlane,
							const cVector2l& avSize, iTexture *apColor, iTexture *apNormal, iTexture *apDepth)=0;
	};

	//-----------------------------------------

};
#endif // HPL_AMBIENT_OCCLUSION_H
