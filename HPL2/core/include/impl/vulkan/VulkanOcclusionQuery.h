/*LICENSE*/

#ifndef HPL_VULKAN_OCCLUSION_QUERY_H
#define HPL_VULKAN_OCCLUSION_QUERY_H

#include <vulkan/vulkan.h>

#include "graphics/OcclusionQuery.h"

namespace hpl {

	//-----------------------------------------

	class cLowLevelGraphicsVulkan;

	//-----------------------------------------

	/**
	 * Uses a slot in the backend's per frame query pool. The engine waits for the result in the same
	 * frame, so when the result is asked for before the commands were submitted, they are submitted then.
	 */
	class cVulkanOcclusionQuery : public iOcclusionQuery
	{
	public:
		cVulkanOcclusionQuery(cLowLevelGraphicsVulkan *apGfx);
		~cVulkanOcclusionQuery();

		void Begin();
		void End();
		bool FetchResults();
		unsigned int GetSampleCount();

	private:
		cLowLevelGraphicsVulkan *mpGfx;

		bool mbActive;					//Has a slot that the result is read from
		bool mbResultsAreFetched;
		int mlSlot;
		unsigned int mlFrameCount;		//Frame the slot belongs to
		unsigned long long mlSubmitCount;	//Submit count at End, if equal now the commands are not submitted
		unsigned int mlLastSampleCount;
	};

	//-----------------------------------------

};
#endif // HPL_VULKAN_OCCLUSION_QUERY_H
