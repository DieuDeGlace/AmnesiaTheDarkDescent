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

#include "impl/PhysicsJointSliderNewton.h"

#include "impl/PhysicsBodyNewton.h"
#include "impl/PhysicsWorldNewton.h"

#include "system/LowLevelSystem.h"

namespace hpl {

	//////////////////////////////////////////////////////////////////////////
	// CONSTRUCTORS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	cPhysicsJointSliderNewton::cPhysicsJointSliderNewton(const tString &asName, 
		iPhysicsBody *apParentBody, iPhysicsBody *apChildBody, 
		iPhysicsWorld *apWorld,const cVector3f &avPivotPoint, const cVector3f& avPinDir)
		: iPhysicsJointNewton<iPhysicsJointSlider>(asName,apParentBody,apChildBody,apWorld,avPivotPoint,avPinDir)
	{
		mfMaxDistance =0;
		mfMinDistance =0;

		mfPreviousDist =0;

		CreateCustomJoint(6);
		//The exact solver (0) gets endless forces when something is stuck between a drawer and what it slides in
		NewtonUserJointSetSolverModel(mpNewtonJoint, 1);

		cMatrixf mtxPinAndPivot = GetMatrixFromPinAndPivot(mvPinDir, mvPivotPoint);
		CalculateLocalMatrix (mtxPinAndPivot, m_mtxLocalPinPivot0, m_mtxLocalPinPivot1);
	}

	//-----------------------------------------------------------------------

	cPhysicsJointSliderNewton::~cPhysicsJointSliderNewton()
	{

	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// PUBLIC METHODS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------
	
	void cPhysicsJointSliderNewton::SetMaxDistance(float afX)
	{
		mfMaxDistance = afX;
	}
	void cPhysicsJointSliderNewton::SetMinDistance(float afX)
	{
		mfMinDistance = afX;
	}
	float cPhysicsJointSliderNewton::GetMaxDistance()
	{
		return mfMaxDistance;
	}
	float cPhysicsJointSliderNewton::GetMinDistance()
	{
		return mfMinDistance;
	}
	
	//-----------------------------------------------------------------------

	cVector3f cPhysicsJointSliderNewton::GetVelocity()
	{
		cVector3f vVel = mpChildBody->GetLinearVelocity();
		if(mpParentBody) vVel -= mpParentBody->GetLinearVelocity();

		return GetPinDir() * cMath::Vector3Dot(vVel, GetPinDir());
	}
	cVector3f cPhysicsJointSliderNewton::GetAngularVelocity()
	{
		return cVector3f(0,0,0);
	}
	float cPhysicsJointSliderNewton::GetForceSize()
	{
		float fSize = 0;

		//Only get for the linear rows!
		for(int i=0; i<2; ++i)
			fSize += fabs(NewtonUserJointGetRowForce(mpNewtonJoint, i));
		return fSize;
	}


	//-----------------------------------------------------------------------

	float cPhysicsJointSliderNewton::GetDistance()
	{
		cMatrixf mtxPinPivot0;
		cMatrixf mtxPinPivot1;

		CalculateGlobalMatrix (	m_mtxLocalPinPivot0, m_mtxLocalPinPivot1, mtxPinPivot0, mtxPinPivot1);

		return cMath::Vector3Dot(mtxPinPivot0.GetTranslation() - mtxPinPivot1.GetTranslation(), mtxPinPivot1.GetTranspose().GetUp());
	}
	float cPhysicsJointSliderNewton::GetAngle()
	{
		return 0;
	}
	
	//-----------------------------------------------------------------------
	
	//////////////////////////////////////////////////////////////////////////
	// STATIC CALLBACKS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	void cPhysicsJointSliderNewton::SubmitConstraints (dFloat afTimestep, int alThreadIndex)
	{
		cMatrixf mtxPinPivot0;
		cMatrixf mtxPinPivot1;

		// calculate the position of the pivot point and the Jacobian direction vectors, in global space.
		CalculateGlobalMatrix (	m_mtxLocalPinPivot0, m_mtxLocalPinPivot1, mtxPinPivot0, mtxPinPivot1);

		cVector3f vPinPivot0Pos = mtxPinPivot0.GetTranslation();
		cVector3f vPinPivot1Pos = mtxPinPivot1.GetTranslation();

		cMatrixf mtxPinPivot0Inv = mtxPinPivot0.GetTranspose();
		cMatrixf mtxPinPivot1Inv = mtxPinPivot1.GetTranspose();

		cVector3f vRight = mtxPinPivot1Inv.GetRight();
		cVector3f vPin = mtxPinPivot1Inv.GetUp();
		cVector3f vForward = mtxPinPivot1Inv.GetForward();

		float fDistance = cMath::Vector3Dot(vPinPivot0Pos - vPinPivot1Pos, vPin);

		// Restrict the movement to the line along the pin
		cVector3f vPosOnLine = vPinPivot1Pos + vPin * fDistance;
		NewtonUserJointAddLinearRow (mpNewtonJoint, vPinPivot0Pos.v, vPosOnLine.v, vRight.v);
		NewtonUserJointAddLinearRow (mpNewtonJoint, vPinPivot0Pos.v, vPosOnLine.v, vForward.v);

		// Do not allow any rotation, the error is the rotation from the child to the parent
		cVector3f vRotError = (	cMath::Vector3Cross(mtxPinPivot0Inv.GetRight(), vRight) +
								cMath::Vector3Cross(mtxPinPivot0Inv.GetUp(), vPin) +
								cMath::Vector3Cross(mtxPinPivot0Inv.GetForward(), vForward)) * 0.5f;
		NewtonUserJointAddAngularRow (mpNewtonJoint, cMath::Vector3Dot(vRotError, vRight), vRight.v);
		NewtonUserJointAddAngularRow (mpNewtonJoint, cMath::Vector3Dot(vRotError, vPin), vPin.v);
		NewtonUserJointAddAngularRow (mpNewtonJoint, cMath::Vector3Dot(vRotError, vForward), vForward.v);

		//////////////////////////
		//Check limits
		if(mfMinDistance == 0 && mfMaxDistance == 0) return;

		//Avoid oscillation
		CheckLimitAutoSleep(this, mfMinDistance,mfMaxDistance,fDistance);

		///////////////
		//Min
		if (fDistance < mfMinDistance)
		{
			OnMinLimit();

			cVector3f vStop = vPinPivot1Pos + vPin * mfMinDistance;
			NewtonUserJointAddLinearRow (mpNewtonJoint, vPinPivot0Pos.v, vStop.v, vPin.v);

			// allow the joint to move back freely
			NewtonUserJointSetRowMinimumFriction (mpNewtonJoint, 0.0f);
		}
		///////////////
		//Max
		else if (fDistance > mfMaxDistance)
		{
			OnMaxLimit();

			cVector3f vStop = vPinPivot1Pos + vPin * mfMaxDistance;
			NewtonUserJointAddLinearRow (mpNewtonJoint, vPinPivot0Pos.v, vStop.v, vPin.v);

			// allow the joint to move back freely
			NewtonUserJointSetRowMaximumFriction (mpNewtonJoint, 0.0f);
		}
		else
		{
			if(mpParentBody ==NULL || mpParentBody->GetMass()==0)
			{
				if( (mbStickyMaxLimit && mfPreviousDist > mfMaxDistance) ||
					(mbStickyMinLimit && mfPreviousDist < mfMinDistance) )
				{
					mpChildBody->SetAngularVelocity(0);
					mpChildBody->SetLinearVelocity(0);
				}
			}

			OnNoLimit();
		}

		mfPreviousDist = fDistance;
	}

	//-----------------------------------------------------------------------

}
