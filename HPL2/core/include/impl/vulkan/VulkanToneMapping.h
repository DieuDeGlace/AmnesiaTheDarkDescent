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

#ifndef HPL_VULKAN_TONE_MAPPING_H
#define HPL_VULKAN_TONE_MAPPING_H

#include "graphics/ToneMapping.h"
#include "impl/vulkan/VulkanCompute.h"

namespace hpl {

	class cLowLevelGraphicsVulkan;

	//-----------------------------------------

	/**
	 * The filmic curve from Uncharted 2 by John Hable, in compute. The exposure is set so that dark colors
	 * look the same as without it.
	 */
	class cVulkanToneMapping : public iToneMapping
	{
	public:
		cVulkanToneMapping();
		~cVulkanToneMapping();

		bool Init(cLowLevelGraphicsVulkan *apGfx, cVulkanDevice *apDevice);
		void Destroy();

		void SetActive(bool abX){ mbActive = abX;}
		bool IsActive(){ return mbActive;}

		void SetMaxBrightness(float afX);

		void Render(const cVector2l& avSize, iTexture *apColor);

	private:
		cLowLevelGraphicsVulkan *mpGfx;
		cVulkanDevice *mpDevice;
		bool mbActive;
		bool mbFormatWarned;
		float mfMaxBrightness;
		float mfExposure;

		cVulkanCompute mPass;
	};

	//-----------------------------------------

};
#endif // HPL_VULKAN_TONE_MAPPING_H
