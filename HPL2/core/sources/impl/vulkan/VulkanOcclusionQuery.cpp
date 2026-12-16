/*LICENSE*/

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
