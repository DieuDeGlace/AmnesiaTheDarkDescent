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

//Physics test: hits a breakable glass case with a chair and checks that the energy of the hit is enough to break it.
//Same energy calculation as cLuxProp_Object_BodyCallback::OnBodyCollide and same shapes as display.ent and chair_wood02.ent.

#include "impl/LowLevelPhysicsNewton.h"
#include "physics/PhysicsWorld.h"
#include "physics/PhysicsBody.h"
#include "physics/PhysicsMaterial.h"
#include "physics/CollideShape.h"
#include "math/Math.h"
#include "system/LowLevelSystem.h"
#include "system/Platform.h"

#include <cstdio>

using namespace hpl;

int hplMain(const tString &asCommandLine){ return 0;}

static const float kfTimeStep = 1.0f / 60.0f;
static const float kfMinEnergy = 3.0f;

//-----------------------------------------------------------------------

class cBreakCallback : public iPhysicsBodyCallback
{
public:
	cBreakCallback() : mfMaxEnergy(0), mlHits(0), mlInvalid(0) {}

	bool OnAABBCollide(iPhysicsBody *apBody, iPhysicsBody *apCollideBody){ return true;}

	void OnBodyCollide(iPhysicsBody *apBody, iPhysicsBody *apCollideBody, cPhysicsContactData* apContactData)
	{
		++mlHits;
		float fTotalEnergy =0;
		iPhysicsBody* vBodies[2] = {apBody, apCollideBody};
		for(int i=0; i<2; ++i)
		{
			iPhysicsBody *pBody = vBodies[i];
			if(pBody->GetMass()==0) continue;

			cVector3f vCenter = cMath::MatrixMul(pBody->GetLocalMatrix(),pBody->GetMassCentre());
			cVector3f vVel = pBody->GetVelocityAtPosition(apContactData->mvContactPosition);
			cVector3f vNormal = apContactData->mvContactNormal;
			if(cMath::Vector3Dot(apContactData->mvContactPosition - vCenter, vNormal) <= 0) vNormal = vNormal * -1;

			fTotalEnergy += (vNormal * cMath::Vector3Dot(vNormal, vVel)).Length() * pBody->GetMass();
		}
		if(!(fTotalEnergy >= 0)) ++mlInvalid;
		if(fTotalEnergy > mfMaxEnergy) mfMaxEnergy = fTotalEnergy;
	}

	float mfMaxEnergy;
	int mlHits;
	int mlInvalid;
};

//-----------------------------------------------------------------------

static iPhysicsBody* CreateBody(iPhysicsWorld *apWorld, const tString& asName, const float (*apBoxes)[6], int alNum, float afMass, iPhysicsMaterial *apMaterial)
{
	tCollideShapeVec vShapes;
	for(int i=0; i<alNum; ++i)
	{
		cMatrixf mtxOffset = cMath::MatrixTranslate(cVector3f(apBoxes[i][3], apBoxes[i][4], apBoxes[i][5]));
		vShapes.push_back(apWorld->CreateBoxShape(cVector3f(apBoxes[i][0], apBoxes[i][1], apBoxes[i][2]), &mtxOffset));
	}
	iPhysicsBody *pBody = apWorld->CreateBody(asName, apWorld->CreateCompundShape(vShapes));
	//Same order as cEntityLoader_Object
	pBody->SetMass(afMass);
	pBody->SetAngularDamping(afMass > 0 ? 0.3f : 0);
	pBody->SetLinearDamping(afMass > 0 ? 0.3f : 0);
	pBody->SetMaxAngularSpeed(afMass > 0 ? 16.0f : 0);
	pBody->SetMaxLinearSpeed(afMass > 0 ? 16.0f : 0);
	pBody->SetMaterial(apMaterial);
	return pBody;
}

//-----------------------------------------------------------------------

struct cHit
{
	const char *msName;
	cVector3f mvStart;
	cVector3f mvVelocity;
	float mfMass;
	bool mbHeld;	//Keeps the speed and has no gravity, like an object that the player holds
	bool mbRestFirst;	//Lies on the glass before the hit
};

static bool TestHit(const cHit& aHit, bool abContinuous)
{
	static const float vWood[][6] = {	{0.13f,0.65f,0.13f, -0.314f,0.323f,0.314f}, {0.13f,0.65f,0.13f, 0.317f,0.323f,0.314f},
										{0.13f,0.65f,0.13f, 0.317f,0.323f,-0.315f}, {0.13f,0.65f,0.13f, -0.314f,0.323f,-0.315f},
										{0.8f,0.15f,0.8f, -0.002f,0.729f,0.002f} };
	static const float vGlass[][6] = {	{0.7f,0.03f,0.7f, -0.002f,0.914f,0.002f}, {0.03f,0.13f,0.75f, 0.377f,0.867f,-0.004f},
										{0.03f,0.13f,0.75f, -0.373f,0.867f,-0.004f}, {0.75f,0.13f,0.03f, 0.002f,0.867f,0.373f},
										{0.75f,0.13f,0.03f, 0.002f,0.867f,-0.370f} };
	static const float vChair[][6] = {	{0.45f,0.06f,0.45f, 0,0,0}, {0.45f,0.6f,0.05f, 0,0.33f,-0.2f},
										{0.05f,0.45f,0.05f, 0.2f,-0.25f,0.2f}, {0.05f,0.45f,0.05f, -0.2f,-0.25f,0.2f},
										{0.05f,0.45f,0.05f, 0.2f,-0.25f,-0.2f}, {0.05f,0.45f,0.05f, -0.2f,-0.25f,-0.2f} };

	cLowLevelPhysicsNewton physics;
	iPhysicsWorld *pWorld = physics.CreateWorld();
	pWorld->SetGravity(cVector3f(0,-9.8f,0));
	pWorld->SetMaxTimeStep(kfTimeStep);
	pWorld->SetAccuracyLevel(ePhysicsAccuracy_Medium);

	iPhysicsMaterial *pWoodMat = pWorld->CreateMaterial("Wood");
	iPhysicsMaterial *pGlassMat = pWorld->CreateMaterial("Glass");

	//Placed in the world after the mass has been set, like all entities in a map
	const cVector3f vTablePos(8.25f, 0, -25.75f);
	const cMatrixf mtxTable = cMath::MatrixMul(cMath::MatrixTranslate(vTablePos), cMath::MatrixRotateY(-0.047483f));

	iPhysicsBody *pTable = CreateBody(pWorld, "Table", vWood, 5, 0, pWoodMat);
	pTable->SetMatrix(mtxTable);
	iPhysicsBody *pGlass = CreateBody(pWorld, "Glass", vGlass, 5, 0, pGlassMat);
	pGlass->SetContinuousCollision(true);
	pGlass->SetMatrix(mtxTable);
	cBreakCallback callback;
	pGlass->AddBodyCallback(&callback);

	iPhysicsBody *pChair = CreateBody(pWorld, "Chair", vChair, 6, aHit.mfMass, pWoodMat);
	pChair->SetContinuousCollision(abContinuous);
	pChair->SetGravity(aHit.mbHeld==false);
	pChair->SetPosition(vTablePos + aHit.mvStart);

	if(aHit.mbRestFirst)
	{
		for(int i=0; i<120; ++i) pWorld->Simulate(kfTimeStep);
		callback.mfMaxEnergy = 0;
	}
	if(aHit.mbHeld)
	{
		pChair->SetLinearVelocity(aHit.mvVelocity);
	}
	//Same as cLuxPlayerState_InteractGrab, the mass is low while the object is held
	else
	{
		pChair->SetMass(aHit.mfMass * 0.1f);
		pChair->SetGravity(false);
		for(int i=0; i<10; ++i)
		{
			pChair->SetLinearVelocity(0);
			pWorld->Simulate(kfTimeStep);
		}
		pChair->SetLinearVelocity(0);
		pChair->SetAngularVelocity(0);
		pChair->AddImpulse(aHit.mvVelocity);
		pChair->SetGravity(true);
		pChair->SetMass(aHit.mfMass);
	}

	for(int i=0; i<90; ++i)
	{
		if(aHit.mbHeld) pChair->SetLinearVelocity(aHit.mvVelocity);
		pWorld->Simulate(kfTimeStep);
	}

	bool bOk = callback.mfMaxEnergy > kfMinEnergy && callback.mlInvalid == 0;
	printf("%s %s%s: energy %.2f, %d contacts, %d invalid\n", bOk ? "PASS" : "FAIL", aHit.msName, abContinuous ? " (continuous)" : "", callback.mfMaxEnergy, callback.mlHits, callback.mlInvalid);

	hplDelete(pWorld);
	return bOk;
}

//-----------------------------------------------------------------------

int main(int argc, char *argv[])
{
	SetLogFile(_W("physics_break_test.log"));

	const cHit vHits[] = {
		{"thrown down at 8 m/s",			cVector3f(0,2.2f,0),		cVector3f(0,-8,0),		8, false, false},
		{"thrown from the side at 8 m/s",	cVector3f(0,1.5f,1.8f),		cVector3f(0,-2,-7.7f),	8, false, false},
		{"thrown from close by",			cVector3f(0,1.45f,0.3f),	cVector3f(0,-5.6f,-5.6f), 8, false, false},
		{"dropped from 0.5 m",				cVector3f(0,1.9f,0),		cVector3f(0,0,0),		8, false, false},
		{"pushed while on the glass",		cVector3f(0,1.41f,0),		cVector3f(0,-8,0),		8, false, true},
		{"held, swung at 5 m/s",			cVector3f(0,2.0f,0),		cVector3f(0,-5,0),		0.8f, true, false},
	};

	bool bAllOk = true;
	for(size_t i=0; i<sizeof(vHits)/sizeof(vHits[0]); ++i)
	{
		if(TestHit(vHits[i], true)==false) bAllOk = false;
		if(TestHit(vHits[i], false)==false) bAllOk = false;
	}

	printf("%s\n", bAllOk ? "ALL PASSED" : "FAILED");
	return bAllOk ? 0 : 1;
}