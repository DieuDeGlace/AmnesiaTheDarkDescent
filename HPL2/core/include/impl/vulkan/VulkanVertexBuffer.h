/*LICENSE*/

#ifndef HPL_VULKAN_VERTEX_BUFFER_H
#define HPL_VULKAN_VERTEX_BUFFER_H

#include <vulkan/vulkan.h>

#include "impl/VertexBufferOpenGL.h"

namespace hpl {

	//-----------------------------------------

	class cLowLevelGraphicsVulkan;

	//-----------------------------------------

	/**
	 * Keeps the CPU arrays of the OpenGL base class and mirrors them in GPU memory.
	 * Static buffers get their own buffer (a new one each update), dynamic and stream buffers are
	 * written to the frame's ring buffer, and again from the CPU arrays if drawn in a later frame.
	 */
	class cVulkanVertexBuffer : public iVertexBufferOpenGL
	{
	public:
		cVulkanVertexBuffer(cLowLevelGraphicsVulkan* apGfx, eVertexBufferType aType,
							eVertexBufferDrawType aDrawType,eVertexBufferUsageType aUsageType,
							int alReserveVtxSize,int alReserveIdxSize);
		~cVulkanVertexBuffer();

		void UpdateData(tVertexElementFlag aTypes, bool abIndices);

		void Draw(eVertexBufferDrawType aDrawType = eVertexBufferDrawType_LastEnum);
		void DrawIndices(unsigned int *apIndices, int alCount,
						eVertexBufferDrawType aDrawType = eVertexBufferDrawType_LastEnum);

		void Bind();
		void UnBind();

	private:
		void CompileSpecific();
		iVertexBufferOpenGL* CreateDataCopy(tVertexElementFlag aFlags, eVertexBufferDrawType aDrawType,
											eVertexBufferUsageType aUsageType,
											int alReserveVtxSize,int alReserveIdxSize);

		bool IsStatic(){ return mUsageType == eVertexBufferUsageType_Static;}
		void UploadStatic();
		void UploadToRing();
		void DestroyStatic();
		void GetVertexInput(class cVulkanVertexInput *apInput);

		cLowLevelGraphicsVulkan *mpGfx;

		//One buffer holding all element arrays and the indices
		VkBuffer mBuffer;
		void *mpAlloc;
		std::vector<VkDeviceSize> mvElementOffset;
		VkDeviceSize mlIndexOffset;

		//Ring copy for dynamic buffers
		unsigned long long mlRingFrame;
		unsigned long long mlRingGeneration;
		bool mbCompiled;
	};

	//-----------------------------------------

};
#endif // HPL_VULKAN_VERTEX_BUFFER_H
