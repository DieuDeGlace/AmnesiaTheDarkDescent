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

#include "impl/vulkan/VulkanOcclusionQuery.h"
#include "impl/vulkan/LowLevelGraphicsVulkan.h"

namespace hpl {

	//////////////////////////////////////////////////////////////////////////
	// CONSTRUCTORS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	cVulkanOcclusionQuery::cVulkanOcclusionQuery(cLowLevelGraphicsVulkan *apGfx)
	{
		mpGfx = apGfx;
		mbActive = false;
		mbResultsAreFetched = true;
		mlSlot = -1;
		mlFrameCount = 0;
		mlSubmitCount = 0;
		mlLastSampleCount = 0;
	}

	cVulkanOcclusionQuery::~cVulkanOcclusionQuery()
	{
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// PUBLIC METHODS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	void cVulkanOcclusionQuery::Begin()
	{
		mbResultsAreFetched = false;
		mbActive = mpGfx->BeginQuery(&mlSlot, &mlFrameCount);
	}

	void cVulkanOcclusionQuery::End()
	{
		if(mbActive==false) return;
		mpGfx->EndQuery(mlSlot);
		mlSubmitCount = mpGfx->GetDevice()->GetSubmitCount();
	}

	//-----------------------------------------------------------------------

	bool cVulkanOcclusionQuery::FetchResults()
	{
		if(mbResultsAreFetched) return true;

		//No slot (pool full), count it as visible
		if(mbActive==false)
		{
			mlLastSampleCount = 1;
			mbResultsAreFetched = true;
			return true;
		}

		//The commands have to reach the GPU before the result can come back
		if(mlSubmitCount == mpGfx->GetDevice()->GetSubmitCount())
		{
			mpGfx->FlushAndWait();
		}

		mlLastSampleCount = mpGfx->GetQueryResult(mlSlot, mlFrameCount);
		mbResultsAreFetched = true;
		mbActive = false;
		return true;
	}

	//-----------------------------------------------------------------------

	unsigned int cVulkanOcclusionQuery::GetSampleCount()
	{
		return mlLastSampleCount;
	}

	//-----------------------------------------------------------------------
}
