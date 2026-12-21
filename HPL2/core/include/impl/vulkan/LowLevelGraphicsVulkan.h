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

#ifndef HPL_LOWLEVELGRAPHICS_VULKAN_H
#define HPL_LOWLEVELGRAPHICS_VULKAN_H

#include <vulkan/vulkan.h>

#include "graphics/LowLevelGraphics.h"
#include "math/MathTypes.h"

#include "impl/vulkan/VulkanDevice.h"
#include "impl/vulkan/VulkanSwapChain.h"
#include "impl/vulkan/VulkanShaderTranslator.h"
#include "impl/vulkan/VulkanShaderCompiler.h"
#include "impl/vulkan/VulkanLighting.h"
#include "impl/vulkan/VulkanAmbientOcclusion.h"
#include "impl/vulkan/VulkanToneMapping.h"
#include "impl/vulkan/VulkanAntiAliasing.h"

#include <map>
#include <vector>

struct SDL_Window;

namespace hpl {

	//-----------------------------------------

	class cVulkanTexture;
	class cVulkanProgram;
	class cVulkanFrameBuffer;
	class cVulkanVertexBuffer;
	class cVulkanDepthStencilBuffer;

	//-----------------------------------------

	//Sample count for queries that have no result, must be above any visibility limit the engine uses
	#define kVulkanQuerySamplesVisible 0xFFFF

	//-----------------------------------------

	/**
	 * Memory from the per frame ring buffer, valid until the frame is done on the GPU.
	 */
	class cVulkanRingAlloc
	{
	public:
		VkBuffer mBuffer;
		VkDeviceSize mlOffset;
		void *mpData;
	};

	//-----------------------------------------

	/**
	 * Where each vertex attribute (location) comes from in a draw.
	 */
	class cVulkanVertexInput
	{
	public:
		cVulkanVertexInput();

		void Set(int alLocation, VkBuffer aBuffer, VkDeviceSize alOffset, unsigned int alStride, VkFormat aFormat);

		VkBuffer mvBuffer[kVulkanAttrib_Count];
		VkDeviceSize mvOffset[kVulkanAttrib_Count];
		unsigned int mvStride[kVulkanAttrib_Count];
		VkFormat mvFormat[kVulkanAttrib_Count];
	};

	//-----------------------------------------

	/**
	 * Everything a pipeline is created from. Compared with memcmp, so always zero it first.
	 */
	class cVulkanPipelineKey
	{
	public:
		cVulkanPipelineKey();
		bool operator<(const cVulkanPipelineKey& aKey) const;

		unsigned int mlProgramId;
		unsigned int mlVertexStride[kVulkanAttrib_Count];
		int mlVertexFormat[kVulkanAttrib_Count];
		int mlTopology;
		int mlBlendActive;
		int mlBlendFunc[4];
		int mlColorWriteMask;
		int mlColorFormatNum;
		int mlColorFormat[kMaxDrawColorBuffers];
		int mlDepthFormat;
		int mlStencilFormat;
	};

	//-----------------------------------------

	/**
	 * Sampler settings. Compared with memcmp, so always zero it first.
	 */
	class cVulkanSamplerKey
	{
	public:
		cVulkanSamplerKey();
		bool operator<(const cVulkanSamplerKey& aKey) const;

		int mlMinFilter;
		int mlMagFilter;
		int mlMipMode;
		int mlHasMips;
		int mlWrap[3];
		float mfAnisotropy;
		int mlCompare;
		int mlCompareOp;
		int mlUnnormalized;
	};

	//-----------------------------------------

	/**
	 * The renderer's own back buffer, copied to the swap chain at the end of the frame.
	 */
	class cVulkanBackBuffer
	{
	public:
		cVulkanBackBuffer();

		VkImage mColorImage;
		void *mpColorAlloc;
		VkImageView mColorView;
		VkImage mDepthImage;
		void *mpDepthAlloc;
		VkImageView mDepthView;
		cVector2l mvSize;
	};

	//-----------------------------------------

	/**
	 * What is being rendered to, set up when rendering begins.
	 */
	class cVulkanRenderTarget
	{
	public:
		cVulkanRenderTarget();

		int mlColorNum;
		VkImageView mvColorView[kMaxDrawColorBuffers];
		VkFormat mvColorFormat[kMaxDrawColorBuffers];
		VkImageView mDepthView;
		VkImageView mStencilView;
		VkFormat mDepthFormat;
		VkFormat mStencilFormat;
		cVector2l mvSize;		//Smallest attachment
	};

	//-----------------------------------------

	typedef std::map<cVulkanPipelineKey, VkPipeline> tVulkanPipelineMap;
	typedef tVulkanPipelineMap::iterator tVulkanPipelineMapIt;

	typedef std::map<cVulkanSamplerKey, VkSampler> tVulkanSamplerMap;
	typedef tVulkanSamplerMap::iterator tVulkanSamplerMapIt;

	typedef std::map<unsigned int, cVulkanProgram*> tVulkanProgramMap;
	typedef tVulkanProgramMap::iterator tVulkanProgramMapIt;

	//-----------------------------------------

	enum eVulkanFrameTimer
	{
		eVulkanFrameTimer_Start,
		eVulkanFrameTimer_GBufferStart,
		eVulkanFrameTimer_LightingStart,
		eVulkanFrameTimer_LightingEnd,
		eVulkanFrameTimer_AntiAliasingStart,
		eVulkanFrameTimer_AntiAliasingEnd,
		eVulkanFrameTimer_End,
		eVulkanFrameTimer_LastEnum
	};

	enum eVulkanFrameWait
	{
		eVulkanFrameWait_NextFrame,		//From the swap to the next draw, the engine updates the game there
		eVulkanFrameWait_Query,			//Occlusion queries that are not done yet
		eVulkanFrameWait_Fence,			//The GPU is still busy with an older frame
		eVulkanFrameWait_Present,		//The swap chain, includes vsync
		eVulkanFrameWait_LastEnum
	};

	//-----------------------------------------

	class cLowLevelGraphicsVulkan : public iLowLevelGraphics
	{
	public:
		cLowLevelGraphicsVulkan();
		~cLowLevelGraphicsVulkan();

		/////////////// GENERAL SETUP ///////////////////////

		bool Init(	int alWidth, int alHeight, int alDisplay, int alBpp, int abFullscreen, int alMultisampling,
					eGpuProgramFormat aGpuProgramFormat,const tString& asWindowCaption,
					const cVector2l &avWindowPos);

		/**
		 * Sets up the device and an offscreen back buffer without a window. Used by the tests.
		 */
		bool InitOffscreen(int alWidth, int alHeight, bool abValidation);

		eGpuProgramFormat GetGpuProgramFormat(){ return eGpuProgramFormat_GLSL;}

		int GetCaps(eGraphicCaps aType);

		void ShowCursor(bool abX);
		void SetWindowGrab(bool abX);
		void SetRelativeMouse(bool abX);
		void SetWindowCaption(const tString &asName);
		bool GetWindowMouseFocus();
		bool GetWindowInputFocus();
		bool GetWindowIsVisible();

		bool GetFullscreenModeActive() { return mbFullscreen; }

		void SetVsyncActive(bool abX, bool abAdaptive);
		void SetMultisamplingActive(bool abX);
		void SetGammaCorrection(float afX);
		float GetGammaCorrection();

		int GetMultisampling(){ return 0;}

		iLighting* GetLighting(){ return &mLighting; }
		iAmbientOcclusion* GetAmbientOcclusion(){ return mbAmbientOcclusionReady ? &mAmbientOcclusion : NULL; }
		iToneMapping* GetToneMapping(){ return &mToneMapping; }
		iAntiAliasing* GetAntiAliasing(){ return mbAntiAliasingReady ? &mAntiAliasing : NULL; }

		cVector2f GetScreenSizeFloat();
		const cVector2l& GetScreenSizeInt();

		/////////////// DATA CREATION //////////////////////

		iFontData* CreateFontData(const tString &asName);
		iTexture* CreateTexture(const tString &asName, eTextureType aType, eTextureUsage aUsage);
		iVertexBuffer* CreateVertexBuffer(	eVertexBufferType aType,
											eVertexBufferDrawType aDrawType,
											eVertexBufferUsageType aUsageType,
											int alReserveVtxSize=0,int alReserveIdxSize=0);
		iGpuProgram* CreateGpuProgram(const tString& asName);
		iGpuShader* CreateGpuShader(const tString& asName, eGpuShaderType aType);
		iFrameBuffer* CreateFrameBuffer(const tString& asName);
		iDepthStencilBuffer* CreateDepthStencilBuffer(const cVector2l& avSize, int alDepthBits, int alStencilBits);
		iOcclusionQuery* CreateOcclusionQuery();

		/////////// FRAME BUFFER OPERATIONS ///////

		void ClearFrameBuffer(tClearFrameBufferFlag aFlags);
		void SetClearColor(const cColor& aCol);
		void SetClearDepth(float afDepth);
		void SetClearStencil(int alVal);

		void CopyFrameBufferToTexure(	iTexture* apTex, const cVector2l &avPos,
										const cVector2l &avSize, const cVector2l &avTexOffset=0);
		cBitmap* CopyFrameBufferToBitmap(const cVector2l &avScreenPos=0, const cVector2l &avScreenSize=-1);

		void WaitAndFinishRendering();
		void FlushRendering();
		void SwapBuffers();
		void OnGBufferStart(){ WriteFrameTimer(eVulkanFrameTimer_GBufferStart);}

		void SetCurrentFrameBuffer(iFrameBuffer* apFrameBuffer, const cVector2l &avPos = 0, const cVector2l& avSize = -1);
		iFrameBuffer* GetCurrentFrameBuffer() { return mpFrameBuffer; }
		void SetFrameBufferDrawTargets(int *apTargets, int alNumOfTargets);

		/////////// RENDER STATE ////////////////////////////

		void SetColorWriteActive(bool abR,bool abG,bool abB,bool abA);
		void SetDepthWriteActive(bool abX);
		void SetCullActive(bool abX);
		void SetCullMode(eCullMode aMode);
		void SetDepthTestActive(bool abX);
		void SetDepthTestFunc(eDepthTestFunc aFunc);
		void SetAlphaTestActive(bool abX);
		void SetAlphaTestFunc(eAlphaTestFunc aFunc,float afRef);
		void SetStencilActive(bool abX);
		void SetStencilWriteMask(unsigned int alMask);
		void SetStencil(eStencilFunc aFunc,int alRef, unsigned int aMask,
						eStencilOp aFailOp,eStencilOp aZFailOp,eStencilOp aZPassOp);
		void SetStencilTwoSide(	eStencilFunc aFrontFunc,eStencilFunc aBackFunc,
								int alRef, unsigned int aMask,
								eStencilOp aFrontFailOp,eStencilOp aFrontZFailOp,eStencilOp aFrontZPassOp,
								eStencilOp aBackFailOp,eStencilOp aBackZFailOp,eStencilOp aBackZPassOp);
		void SetScissorActive(bool abX);
		void SetScissorRect(const cVector2l& avPos, const cVector2l& avSize);
		void SetClipPlane(int alIdx, const cPlanef& aPlane);
		cPlanef GetClipPlane(int alIdx);
		void SetClipPlaneActive(int alIdx, bool abX);
		void SetColor(const cColor &aColor);
		void SetBlendActive(bool abX);
		void SetBlendFunc(eBlendFunc aSrcFactor, eBlendFunc aDestFactor);
		void SetBlendFuncSeparate(	eBlendFunc aSrcFactorColor, eBlendFunc aDestFactorColor,
									eBlendFunc aSrcFactorAlpha, eBlendFunc aDestFactorAlpha);
		void SetPolygonOffsetActive(bool abX);
		void SetPolygonOffset(float afBias,float afSlopeScaleBias);

		/////////// MATRIX //////////////////////////////////

		void PushMatrix(eMatrix aMtxType);
		void PopMatrix(eMatrix aMtxType);
		void SetIdentityMatrix(eMatrix aMtxType);
		void SetMatrix(eMatrix aMtxType, const cMatrixf& a_mtxA);
		void SetOrthoProjection(const cVector2f& avSize, float afMin, float afMax);
		void SetOrthoProjection(const cVector3f& avMin, const cVector3f& avMax);

		/////////// TEXTURE OPERATIONS ///////////////////////

		void SetTexture(unsigned int alUnit,iTexture* apTex);
		void SetActiveTextureUnit(unsigned int alUnit);
		void SetTextureEnv(eTextureParam aParam, int alVal);
		void SetTextureConstantColor(const cColor &aColor);

		/////////// DRAWING ///////////////////////////////

		void DrawTriangle(tVertexVec& avVtx);
		void DrawQuad(	const cVector3f &avPos,const cVector2f &avSize, const cColor& aColor=cColor(1,1));
		void DrawQuad(	const cVector3f &avPos,const cVector2f &avSize,
						const cVector2f &avMinTexCoord,const cVector2f &avMaxTexCoord,
						const cColor& aColor=cColor(1,1));
		void DrawQuad(	const cVector3f &avPos,const cVector2f &avSize,
						const cVector2f &avMinTexCoord0,const cVector2f &avMaxTexCoord0,
						const cVector2f &avMinTexCoord1,const cVector2f &avMaxTexCoord1,
						const cColor& aColor=cColor(1,1));
		void DrawQuad(const tVertexVec &avVtx);
		void DrawQuad(const tVertexVec &avVtx, const cColor aCol);
		void DrawQuad(const tVertexVec &avVtx,const float afZ);
		void DrawQuad(const tVertexVec &avVtx,const float afZ,const cColor &aCol);
		void DrawQuadMultiTex(const tVertexVec &avVtx,const tVector3fVec &avExtraUvs);
		void DrawLine(const cVector3f& avBegin, const cVector3f& avEnd, cColor aCol);
		void DrawLine(const cVector3f& avBegin, const cColor& aBeginCol, const cVector3f& avEnd, const cColor& aEndCol);
		void DrawBoxMinMax(const cVector3f& avMin, const cVector3f& avMax, cColor aCol);
		void DrawSphere(const cVector3f& avPos, float afRadius, cColor aCol);
		void DrawSphere(const cVector3f& avPos, float afRadius, cColor aColX, cColor aColY, cColor aColZ);
		void DrawLineQuad(const cRect2f& aRect, float afZ, cColor aCol);
		void DrawLineQuad(const cVector3f &avPos,const cVector2f &avSize, cColor aCol);

		/////////// VERTEX BATCHING /////////////////////////

		void AddVertexToBatch(const cVertex *apVtx);
		void AddVertexToBatch(const cVertex *apVtx, const cVector3f* avTransform);
		void AddVertexToBatch(const cVertex *apVtx, const cMatrixf* aMtx);
		void AddVertexToBatch_Size2D(const cVertex *apVtx, const cVector3f* avTransform,
										const cColor* apCol,const float& mfW, const float& mfH);
		void AddVertexToBatch_Raw(	const cVector3f& avPos, const cColor &aColor,
									const cVector3f& avTex);
		void AddTexCoordToBatch(unsigned int alUnit,const cVector3f *apCoord);
		void SetBatchTextureUnitActive(unsigned int alUnit,bool abActive);
		void AddIndexToBatch(int alIndex);
		void FlushTriBatch(tVtxBatchFlag aTypeFlags, bool abAutoClear=true);
		void FlushQuadBatch(tVtxBatchFlag aTypeFlags, bool abAutoClear=true);
		void ClearBatch();

		/////////// VULKAN SPECIFIC /////////////////////////

		cVulkanDevice* GetDevice(){ return &mDevice;}
		cVulkanShaderCompiler* GetShaderCompiler(){ return &mShaderCompiler;}
		cVulkanVaryingRegistry* GetVaryingRegistry(){ return &mVaryingRegistry;}

		/**
		 * Command buffer of the current frame, starts the frame if needed.
		 */
		VkCommandBuffer GetCommandBuffer();
		/**
		 * Ends dynamic rendering, needed before copies and other transfer work.
		 */
		void EndRendering();
		/**
		 * Makes all earlier GPU writes visible to everything after.
		 */
		void FullBarrier();
		/**
		 * Submits what is recorded so far and waits for it. Used for readbacks.
		 */
		void FlushAndWait();

		cVulkanRingAlloc AllocRing(VkDeviceSize alSize, VkDeviceSize alAlign=16);
		/**
		 * Copies indices to the ring. Quads and line loops do not exist in Vulkan, so they are converted and
		 * apDrawType changed. apIndexNum is set to the number of indices to draw, may be 0.
		 */
		cVulkanRingAlloc AllocIndices(const unsigned int *apIndices, int alCount, eVertexBufferDrawType *apDrawType, int *apIndexNum);
		/**
		 * Changes every time ring memory is reused, so data stored in it must be written again. Never 0.
		 */
		unsigned long long GetRingGeneration(){ return mlRingGeneration;}

		VkSampler GetSampler(const cVulkanSamplerKey& aKey);
		VkFormat GetDepthStencilFormat(){ return mDepthStencilFormat;}
		VkFormat GetDepthFormat(int alBits);

		void SetCurrentProgram(cVulkanProgram *apProgram);
		cVulkanProgram* GetCurrentProgram(){ return mpCurrentProgram;}

		/**
		 * Objects tell when they are destroyed so no stale pointers are kept.
		 */
		void OnTextureDestroyed(cVulkanTexture *apTexture);
		void OnFrameBufferDestroyed(cVulkanFrameBuffer *apFrameBuffer);
		void OnProgramDestroyed(cVulkanProgram *apProgram);
		void OnDepthStencilBufferDestroyed(cVulkanDepthStencilBuffer *apBuffer);

		/**
		 * Occlusion queries use slots in a pool per frame in flight. Returns false if there is no free slot.
		 */
		bool BeginQuery(int *apSlot, unsigned int *apFrameCount);
		void EndQuery(int alSlot);
		/**
		 * Returns false if the GPU is not done with the query yet, never waits.
		 */
		bool GetQueryResult(int alSlot, unsigned int alFrameCount, unsigned int *apSampleCount);

		/**
		 * Writes the GPU time at a point in the frame. Only the first time in each frame counts.
		 */
		void WriteFrameTimer(eVulkanFrameTimer aTimer);
		/**
		 * Logs where the time of the frames since the last call went. Loading and time out of focus is not part of it.
		 */
		void LogFrameTimes();

		/**
		 * Draws with the current state. The index buffer may be NULL for non indexed draws.
		 */
		void Draw(	const cVulkanVertexInput& aInput, eVertexBufferDrawType aDrawType,
					VkBuffer aIndexBuffer, VkDeviceSize alIndexOffset, unsigned int alCount);

		/**
		 * Copies the back buffer into a host buffer, for the tests (rows bottom up, like glReadPixels).
		 */
		bool ReadBackBuffer(std::vector<unsigned char>& avPixels);

	private:
		bool InitDevice(VkSurfaceKHR aSurface, bool abValidation);
		bool CreateBackBuffer(int alWidth, int alHeight);
		void DestroyBackBuffer();
		bool CreatePipelineLayout();
		void CreateDummyTextures();
		void SetupDefaultState();

		void BeginFrameIfNeeded();
		void BeginRenderingIfNeeded();
		void OnNewCommandBuffer();
		void ResetRingForFrame();

		bool ReadQueryResult(int alSlot, unsigned int alFrameCount, unsigned int *apSampleCount);
		void ReadFrameTimers();
		void WriteFramePartTimer(bool abEnd);
		void AddFrameTimes();
		double GetTimeInMs();
		bool CreateRingBlock(VkDeviceSize alSize, VkBuffer *apBuffer, void **apAlloc, unsigned char **apData);

		VkPipeline GetPipeline(const cVulkanPipelineKey& aKey, cVulkanProgram *apProgram);
		cVulkanProgram* GetFixedFunctionProgram();
		void SetDynamicState(VkCommandBuffer aCmd);
		void PushDescriptors(VkCommandBuffer aCmd, cVulkanProgram *apProgram, const cVulkanRingAlloc* apUniforms, const int *apUniformSizes);
		void WriteBuiltins(cVulkanProgram *apProgram, eGpuShaderType aStage, unsigned char *apData);
		cVulkanRingAlloc GetDefaultAttributes();

		void ImmediateBegin();
		void ImmediateVertex(const cVector3f& avPos);
		void ImmediateCircle(const cVector3f& avPos, float afRadius, int alAxis);
		void ImmediateEnd(eVertexBufferDrawType aDrawType);
		void AddBatchVertex(const cVector3f& avPos, const cColor& aColor, const cVector3f& avTex, const cVector3f *apNormal);
		void FlushBatch(eVertexBufferDrawType aDrawType, tVtxBatchFlag aTypeFlags, bool abAutoClear);

		void UpdateRenderTarget();
		/**
		 * The part of the render target inside the scissor. Returns false if it is empty.
		 */
		bool GetScissorRect(VkRect2D *apRect);
		void GetReadImage(VkImage *apImage, VkFormat *apFormat, int *apMip, int *apLayer, cVector2l *apSize);
		/**
		 * Copies an area of an image with 4 bytes per pixel to the CPU, waits for the GPU.
		 */
		bool ReadImage(	VkImage aImage, int alMip, int alLayer, const cVector2l& avPos, const cVector2l& avSize,
						std::vector<unsigned char>& avData);

		//Settings
		cVector2l mvScreenSize;
		int mlDisplay;
		bool mbFullscreen;
		bool mbVSync;
		float mfGammaCorrection;
		bool mbGrab;
		SDL_Window *mpScreen;

		//Vulkan objects
		cVulkanDevice mDevice;
		VkSurfaceKHR mSurface;
		cVulkanSwapChain mSwapChain;
		cVulkanBackBuffer mBackBuffer;
		VkFormat mDepthStencilFormat;
		VkDescriptorSetLayout mDescriptorSetLayout;
		VkPipelineLayout mPipelineLayout;
		VkPipelineCache mPipelineCache;
		tVulkanPipelineMap m_mapPipelines;
		tVulkanSamplerMap m_mapSamplers;
		cVulkanShaderCompiler mShaderCompiler;
		cVulkanVaryingRegistry mVaryingRegistry;
		cVulkanLighting mLighting;
		cVulkanAmbientOcclusion mAmbientOcclusion;
		bool mbAmbientOcclusionReady;
		cVulkanToneMapping mToneMapping;
		cVulkanAntiAliasing mAntiAliasing;
		bool mbAntiAliasingReady;

		//Ring buffer, one per frame in flight
		VkBuffer mvRingBuffer[kVulkanMaxFramesInFlight];
		void *mvRingAlloc[kVulkanMaxFramesInFlight];
		unsigned char *mvRingData[kVulkanMaxFramesInFlight];
		VkDeviceSize mlRingSize;
		unsigned long long mlRingGeneration;
		VkDeviceSize mlUniformAlign;
		//Block allocated from now, the frame's ring or an extra block when it is full
		VkBuffer mCurRingBuffer;
		unsigned char *mpCurRingData;
		VkDeviceSize mlCurRingSize;
		VkDeviceSize mlRingOffset;

		//Frame state
		bool mbRenderingActive;
		VkCommandBuffer mCurrentCmd;
		bool mbWorkRecorded;			//If there is something worth submitting in the command buffer
		cVulkanRenderTarget mRenderTarget;

		//What is set in the command buffer, so it is not set again for each draw
		cVulkanPipelineKey mLastPipelineKey;
		VkPipeline mLastPipeline;
		VkPipeline mBoundPipeline;
		bool mbDynamicStateDirty;

		//Occlusion queries
		VkQueryPool mvQueryPool[kVulkanMaxFramesInFlight];
		unsigned int mvQueryPoolFrame[kVulkanMaxFramesInFlight];	//Frame count the pool is used by
		int mlQueryCount;
		int mlQueryUsed;
		int mlActiveQuery;		//Slot of the query between Begin and End, -1 if none
		bool mbQueryPoolFullWarned;

		////////////////////////////////
		// Frame times
		VkQueryPool mvFrameTimerPool[kVulkanMaxFramesInFlight];
		int mvFrameTimersWritten[kVulkanMaxFramesInFlight];	//One bit for each timer
		int mvFrameParts[kVulkanMaxFramesInFlight];			//Finished parts of the frame that have been timed, below 0 if they can not be
		double mvFrameCpuTimes[eVulkanFrameWait_LastEnum];		//The current frame
		double mvTotalCpuTimes[eVulkanFrameWait_LastEnum];
		double mvTotalGpuTimes[eVulkanFrameTimer_LastEnum];
		double mfTotalFrameTime;
		double mfFrameEndTime;
		double mfTotalGpuIdleTime;
		double mfLastQueryPollTime;
		int mlLastPolledQuery;
		int mlTimedFrames;
		int mlSlowFrames;
		int mlGpuTimedFrames;

		//Frame buffers created, to tell them when attachments are destroyed
		std::vector<cVulkanFrameBuffer*> mvFrameBuffers;

		//Dummy textures for samplers with nothing bound, by sampler type
		cVulkanTexture *mvDummyTexture[eVulkanSamplerType_LastEnum];

		//Fixed function programs, by the texture types on units 0-4
		tVulkanProgramMap m_mapFixedFunctionPrograms;
		std::vector<iGpuShader*> mvFixedFunctionShaders;

		//Render state
		bool mvColorWrite[4];
		bool mbDepthWrite;
		bool mbCullActive;
		eCullMode mCullMode;
		bool mbDepthTestActive;
		eDepthTestFunc mDepthTestFunc;
		bool mbAlphaTestActive;
		eAlphaTestFunc mAlphaTestFunc;
		float mfAlphaTestFuncRef;
		bool mbStencilActive;
		unsigned int mlStencilWriteMask;
		eStencilFunc mvStencilFunc[2];
		int mlStencilRef;
		unsigned int mlStencilMask;
		eStencilOp mvStencilFailOp[2];
		eStencilOp mvStencilZFailOp[2];
		eStencilOp mvStencilZPassOp[2];
		bool mbScissorActive;
		cVector2l mvScissorPos;		//In frame buffer memory rows (like glScissor), set when SetScissorRect is called
		cVector2l mvScissorSize;
		cPlanef mvClipPlanes[kMaxClipPlanes];
		cPlanef mvClipPlanesEye[kMaxClipPlanes];
		bool mvClipPlaneActive[kMaxClipPlanes];
		cColor mCurrentColor;
		bool mbBlendActive;
		eBlendFunc mvBlendFunc[4];
		bool mbPolygonOffsetActive;
		float mfPolygonOffsetBias;
		float mfPolygonOffsetSlope;
		cColor mClearColor;
		float mfClearDepth;
		int mlClearStencil;

		//Frame buffer
		iFrameBuffer* mpFrameBuffer;
		cVector2l mvFrameBufferPos;
		cVector2l mvFrameBufferSize;
		cVector2l mvFrameBufferTotalSize;

		//Matrices, back is current
		std::vector<cMatrixf> mvMatrixStack[eMatrix_LastEnum];

		//Textures
		iTexture* mvCurrentTexture[kMaxTextureUnits];
		cVulkanProgram *mpCurrentProgram;

		//Batch arrays (same layout as the OpenGL backend)
		float* mpVertexArray;
		unsigned int mlVertexCount;
		unsigned int* mpIndexArray;
		unsigned int mlIndexCount;
		unsigned int mlBatchStride;
		unsigned int mlBatchArraySize;

		//Immediate mode vertices: pos3 col4 tex0-4 3 each. Color and tex coords are the current ones (like glColor, glTexCoord)
		std::vector<float> mvImmediateVertices;
		cVector3f mvImmediateTexCoord[5];
		bool mbClearMaskWarned;
	};

	//-----------------------------------------

	extern VkCompareOp GetVulkanCompareOp(int alFunc);	//Same order for depth, alpha and stencil funcs

	//-----------------------------------------

};
#endif // HPL_LOWLEVELGRAPHICS_VULKAN_H
