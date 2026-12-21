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

//Physics test: pushes a held chair into a chest with open drawers and into a cabinet with open doors in many
//different ways, and checks that nothing gets an invalid position or is thrown away and that the drawers and doors
//stay in place. Same shapes as chest_of_drawers_nice.ent, cabinet_nice.ent and chair_nice01.ent, and the same
//forces as cLuxPlayerState_InteractGrab.
//Arguments: first seed, number of seeds

#include "impl/LowLevelPhysicsNewton.h"
#include "physics/PhysicsWorld.h"
#include "physics/PhysicsBody.h"
#include "physics/PhysicsJointHinge.h"
#include "physics/PhysicsJointSlider.h"
#include "physics/PhysicsMaterial.h"
#include "physics/CollideShape.h"
#include "math/Math.h"
#include "math/PidController.h"
#include "system/LowLevelSystem.h"
#include "system/Platform.h"
#include "system/String.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>

using namespace hpl;

int hplMain(const tString &asCommandLine){ return 0;}

static const float kfTimeStep = 1.0f / 60.0f;
static const float kfRoomSize = 6.0f;
static const float kfMaxSpeed = 40.0f;
static const float kfMaxJointError = 0.1f;
static const float kfMaxErrorTime = 0.5f;

//Size, offset and rotation around x
struct cBox
{
	float mvSize[3];
	float mvPos[3];
	float mfAngle;
};

//-----------------------------------------------------------------------

static iPhysicsBody* CreateBody(iPhysicsWorld *apWorld, const tString& asName, const cBox *apBoxes, int alNum, const cVector3f& avPos,
								float afMass, iPhysicsMaterial *apMaterial)
{
	tCollideShapeVec vShapes;
	for(int i=0; i<alNum; ++i)
	{
		const cBox& box = apBoxes[i];
		cMatrixf mtxOffset = cMath::MatrixRotateX(box.mfAngle);
		mtxOffset.SetTranslation(cVector3f(box.mvPos[0], box.mvPos[1], box.mvPos[2]));
		vShapes.push_back(apWorld->CreateBoxShape(cVector3f(box.mvSize[0], box.mvSize[1], box.mvSize[2]), &mtxOffset));
	}
	iPhysicsBody *pBody = apWorld->CreateBody(asName, apWorld->CreateCompundShape(vShapes));
	pBody->SetMaterial(apMaterial);
	pBody->SetPosition(avPos);
	pBody->SetMass(afMass);
	return pBody;
}

//-----------------------------------------------------------------------

static bool IsValid(iPhysicsBody *apBody, const cVector3f& avCentre)
{
	cVector3f vPos = apBody->GetLocalPosition() - avCentre;
	cVector3f vVel = apBody->GetLinearVelocity();
	for(int i=0; i<16; ++i) if(std::isfinite(apBody->GetLocalMatrix().v[i])==false) return false;
	return std::isfinite(vVel.Length()) && vPos.Length() < kfRoomSize*2 && vVel.Length() < kfMaxSpeed;
}

//-----------------------------------------------------------------------

static float gfMaxErrorTime[2] = {0,0};

static bool TestSeed(int alSeed, bool abDoors)
{
	static const cBox vChest[] = {	{{1.6f,0.25f,0.9f}, {0.001f,-0.576f,0}, 0},				{{1.6f,0.02f,0.85f}, {0.001f,-0.106f,0.018f}, 0},
									{{1.6f,0.02f,0.85f}, {0.001f,0.259f,0.018f}, 0},		{{1.6f,0.1f,0.85f}, {0.001f,0.651f,0.018f}, 0},
									{{1.6f,1.13f,0.02f}, {0.001f,0.129f,-0.435f}, 0},
									{{0.05f,0.3f,0.8f}, {0.777f,0.436f,0.031f}, 0},			{{0.05f,0.3f,0.8f}, {-0.777f,0.436f,0.031f}, 0},
									{{0.05f,0.3f,0.8f}, {0.777f,0.076f,0.031f}, 0},			{{0.05f,0.3f,0.8f}, {-0.777f,0.076f,0.031f}, 0},
									{{0.05f,0.3f,0.8f}, {0.777f,-0.278f,0.031f}, 0},		{{0.05f,0.3f,0.8f}, {-0.777f,-0.278f,0.031f}, 0} };
	static const cBox vDrawer[] = {	{{0.02f,0.3f,0.8f}, {0.734f,0.005f,0.018f}, 0},			{{0.02f,0.3f,0.8f}, {-0.734f,0.005f,0.018f}, 0},
									{{1.45f,0.3f,0.02f}, {0.004f,0.004f,-0.419f}, 0},		{{1.45f,0.3f,0.02f}, {0.004f,0.004f,0.419f}, 0},
									{{1.45f,0.01f,0.8f}, {0.004f,-0.150f,0.003f}, 0} };
	static const cBox vCabinet[] = {	{{1.7f,0.5f,1.0f}, {0,1.205f,0.003f}, 0},			{{1.7f,0.35f,1.0f}, {0,-1.280f,0.003f}, 0},
									{{0.05f,2.0f,1.0f}, {-0.820f,-0.070f,0.003f}, 0},		{{0.05f,2.0f,1.0f}, {0.815f,-0.070f,0.003f}, 0},
									{{1.6f,2.0f,0.05f}, {0.008f,-0.070f,-0.478f}, 0} };
	static const cBox vDoor[] = {	{{0.75f,2.0f,0.05f}, {0,0,0}, 0} };
	static const cBox vChair[] = {	{{0.572f,0.7f,0.1f}, {0,0.298f,-0.233f}, -0.0873f},		{{0.572f,0.14f,0.58f}, {0,-0.102f,0.020f}, 0},
									{{0.09f,0.48f,0.1f}, {0.252f,-0.411f,0.246f}, 0},		{{0.09f,0.48f,0.1f}, {-0.252f,-0.411f,0.246f}, 0},
									{{0.09f,0.48f,0.1f}, {0.185f,-0.411f,-0.214f}, 0},		{{0.09f,0.48f,0.1f}, {-0.185f,-0.411f,-0.214f}, 0},
									{{0.572f,0.14f,0.281f}, {0,-0.102f,0.172f}, 0},			{{0.572f,0.14f,0.281f}, {0,-0.102f,0.172f}, 0},
									{{0.572f,0.14f,0.281f}, {0,-0.102f,0.172f}, 0} };
	const cBox vRoom[] = {	{{kfRoomSize,1,kfRoomSize}, {0,abDoors ? -1.95f : -1.2f,0}, 0},			{{kfRoomSize,1,kfRoomSize}, {0,4.0f,0}, 0},
									{{1,6,kfRoomSize}, {kfRoomSize*0.5f,1,0}, 0},			{{1,6,kfRoomSize}, {-kfRoomSize*0.5f,1,0}, 0},
									{{kfRoomSize,6,1}, {0,1,kfRoomSize*0.5f}, 0},			{{kfRoomSize,6,1}, {0,1,-0.95f}, 0} };
	static const float vDrawerY[] = {0.4278f, 0.0671f, -0.2936f};

	std::mt19937 random(alSeed);
	std::uniform_real_distribution<float> unit(0,1);
	auto Range = [&](float afMin, float afMax){ return afMin + (afMax-afMin)*unit(random); };

	cLowLevelPhysicsNewton physics;
	iPhysicsWorld *pWorld = physics.CreateWorld();
	pWorld->SetGravity(cVector3f(0,-9.8f,0));
	pWorld->SetMaxTimeStep(kfTimeStep);
	pWorld->SetAccuracyLevel(ePhysicsAccuracy_Medium);

	iPhysicsMaterial *pMaterial = pWorld->CreateMaterial("Wood");
	pMaterial->SetElasticity(0.1f);
	pMaterial->SetStaticFriction(0.35f);
	pMaterial->SetKineticFriction(0.35f);

	const cVector3f vCentre(18.25f, 0, -25.75f);

	CreateBody(pWorld, "Room", vRoom, 6, vCentre, 0, pMaterial);
	iPhysicsBody *pFurniture = abDoors ?	CreateBody(pWorld, "Cabinet", vCabinet, 5, vCentre, 0, pMaterial) :
											CreateBody(pWorld, "Chest", vChest, 11, vCentre, 0, pMaterial);
	pFurniture->SetContinuousCollision(true);

	const int lParts = abDoors ? 2 : 3;
	iPhysicsBody *vBodies[4];
	iPhysicsJoint *vJoints[3];
	cVector3f vPartStart[3];
	float vErrorTime[3] = {0,0,0};
	for(int i=0; i<lParts; ++i)
	{
		if(abDoors)
		{
			float fSide = i==0 ? -1.0f : 1.0f;
			vPartStart[i] = vCentre + cVector3f(fSide*0.397f,-0.070f,0.477f);
			iPhysicsBody *pDoor = CreateBody(pWorld, "Door" + cString::ToString(i), vDoor, 1, vPartStart[i], 8, pMaterial);
			pDoor->SetLinearDamping(1);
			pDoor->SetAngularDamping(1);
			pDoor->SetMaxLinearSpeed(8);
			pDoor->SetMaxAngularSpeed(8);
			vBodies[i] = pDoor;

			iPhysicsJointHinge *pJoint = pWorld->CreateJointHinge("Hinge", vCentre + cVector3f(fSide*0.773f,-0.092f,0.490f), cVector3f(0,-fSide,0), pFurniture, pDoor);
			pJoint->SetMinAngle(0);
			pJoint->SetMaxAngle(cMath::ToRad(100));
			vJoints[i] = pJoint;
		}
		else
		{
			vPartStart[i] = vCentre + cVector3f(0.001f,vDrawerY[i],0.0129f);
			iPhysicsBody *pDrawer = CreateBody(pWorld, "Drawer" + cString::ToString(i), vDrawer, 5, vPartStart[i], 4, pMaterial);
			pDrawer->SetLinearDamping(1);
			pDrawer->SetAngularDamping(0);
			pDrawer->SetMaxLinearSpeed(4);
			vBodies[i] = pDrawer;

			iPhysicsJointSlider *pJoint = pWorld->CreateJointSlider("Slider", vCentre + cVector3f(-0.007f,vDrawerY[i],0.64f), cVector3f(0,0,1), pFurniture, pDrawer);
			pJoint->SetMinDistance(0);
			pJoint->SetMaxDistance(0.6f);
			pJoint->SetCollideBodies(false);
			vJoints[i] = pJoint;
		}
		vBodies[i]->SetContinuousCollision(true);
		vJoints[i]->SetStickyMinLimit(true);
		vJoints[i]->SetStickyMaxLimit(true);
	}

	const float fMass = 10;
	iPhysicsBody *pChair = CreateBody(pWorld, "Chair", vChair, 9, vCentre + cVector3f(0,0.1f,1.7f), fMass, pMaterial);
	pChair->SetLinearDamping(0.3f);
	pChair->SetAngularDamping(0.2f);
	pChair->SetMaxLinearSpeed(12);
	pChair->SetMaxAngularSpeed(12);
	pChair->SetContinuousCollision(false);
	vBodies[lParts] = pChair;

	////////////////////////////////
	//Hold the chair and move it around, pull and push the drawers now and then
	cPidControllerVec3 forcePid(400,0,40,20), torquePid(40,0,0.4f,20);
	cVector3f vGoal = pChair->GetLocalPosition(), vTarget = vGoal;
	cMatrixf mtxGoalRot = cMatrixf::Identity;
	cVector3f vTurn = 0;
	bool bHeld = false;
	bool bOk = true;
	float vPull[3] = {0,0,0};
	for(int lStep=0; lStep<60*40 && bOk; ++lStep)
	{
		if(lStep%45==0)
		{
			//Mostly in front of or inside the chest
			vTarget = vCentre + cVector3f(Range(-1.0f,1.0f), Range(-0.4f,1.3f), Range(-0.2f,1.4f));
			for(int i=0; i<lParts; ++i) vPull[i] = unit(random) < 0.4f ? Range(-2.5f,2.5f) : 0;
		}
		if(lStep%240==0)
		{
			bHeld = true;
			mtxGoalRot = pChair->GetLocalMatrix().GetRotation();
			vGoal = pChair->GetLocalPosition();
			vTurn = cVector3f(Range(-1.0f,1.0f),Range(-2.0f,2.0f),Range(-1.0f,1.0f));
			forcePid.Reset();
			torquePid.Reset();
			pChair->SetGravity(false);
			pChair->SetMass(fMass*0.1f);
			pChair->SetLinearVelocity(0);
			pChair->SetAngularVelocity(0);
		}
		//Let go or throw it, also let go when it is stuck too far away like the game does
		bool bStuck = bHeld && cMath::Vector3Dist(vGoal, pChair->GetLocalPosition()) > 1.0f;
		if(bHeld && (lStep%240==190 || bStuck))
		{
			bHeld = false;
			if(bStuck==false && unit(random) < 0.5f)
			{
				pChair->SetLinearVelocity(0);
				pChair->SetAngularVelocity(0);
				pChair->AddImpulse(cVector3f(Range(-2,2),Range(-3,1),-6.5f));
			}
			pChair->SetGravity(true);
			pChair->SetMass(fMass);
		}

		vGoal += cMath::Vector3MaxLength(vTarget - vGoal, 3.0f*kfTimeStep);
		if(bHeld)
		{
			mtxGoalRot = cMath::MatrixMul(cMath::MatrixRotate(vTurn * kfTimeStep, eEulerRotationOrder_XYZ), mtxGoalRot);

			cVector3f vForce = forcePid.Output(vGoal - pChair->GetLocalPosition(), kfTimeStep) * pChair->GetMass();
			pChair->AddForce(cMath::Vector3MaxLength(vForce, 10000));

			cMatrixf mtxGoalInv = cMath::MatrixInverse(mtxGoalRot);
			cMatrixf mtxBodyInv = cMath::MatrixInverse(pChair->GetLocalMatrix());
			cVector3f vSpeed = cMath::Vector3Cross(mtxBodyInv.GetUp(), mtxGoalInv.GetUp()) * cMath::Vector3Angle(mtxGoalInv.GetUp(), mtxBodyInv.GetUp()) * 100;
			vSpeed += cMath::Vector3Cross(mtxBodyInv.GetRight(), mtxGoalInv.GetRight()) * cMath::Vector3Angle(mtxGoalInv.GetRight(), mtxBodyInv.GetRight()) * 100;
			if(vSpeed.Length() > 6) vSpeed = vSpeed / vSpeed.Length() * 6.0f;

			cVector3f vTorque = torquePid.Output(vSpeed - pChair->GetAngularVelocity(), kfTimeStep);
			vTorque = cMath::MatrixMul(pChair->GetInertiaMatrix(), vTorque);
			pChair->AddTorque(cMath::Vector3MaxLength(vTorque, 10000));
		}
		for(int i=0; i<lParts; ++i)
			if(vPull[i]!=0) vBodies[i]->AddForce(cVector3f(0,0,(vPull[i] - vBodies[i]->GetLinearVelocity().z) * 6.0f * vBodies[i]->GetMass()));

		pWorld->Update(kfTimeStep);

		//How long the drawers are away from their rails and the doors from their hinges, a hard push may move them for a moment
		for(int i=0; i<lParts; ++i)
		{
			cVector3f vError = vBodies[i]->GetLocalPosition() - vPartStart[i];
			if(abDoors)
			{
				cVector3f vHinge = vCentre + cVector3f(i==0 ? -0.773f : 0.773f,-0.092f,0.490f);
				vError = cMath::MatrixMul(vBodies[i]->GetLocalMatrix(), vHinge - vPartStart[i]) - vHinge;
			}
			else vError.z = cMath::Max(cMath::Max(-vError.z, vError.z - 0.6f), 0.0f);
			vErrorTime[i] = vError.Length() > kfMaxJointError ? vErrorTime[i] + kfTimeStep : 0;
			gfMaxErrorTime[abDoors ? 1 : 0] = cMath::Max(gfMaxErrorTime[abDoors ? 1 : 0], vErrorTime[i]);
		}

		for(int i=0; i<=lParts; ++i)
		{
			if(IsValid(vBodies[i], vCentre)) continue;
			cVector3f vPos = vBodies[i]->GetLocalPosition() - vCentre;
			printf("FAIL %s, seed %d, step %d, %s: %s at %s, speed %s, spin %s\n", abDoors ? "doors" : "drawers", alSeed, lStep, bHeld ? "held" : "free",
				vBodies[i]->GetName().c_str(), vPos.ToString().c_str(), vBodies[i]->GetLinearVelocity().ToString().c_str(), vBodies[i]->GetAngularVelocity().ToString().c_str());
			bOk = false;
		}
	}

	hplDelete(pWorld);
	return bOk;
}

//-----------------------------------------------------------------------

int main(int argc, char *argv[])
{
	int lFirst = argc > 1 ? atoi(argv[1]) : 0;
	int lNum = argc > 2 ? atoi(argv[2]) : 20;

	char sLog[64];
	snprintf(sLog, sizeof(sLog), "physics_drawer_test_%d.log", lFirst);
	SetLogFile(cString::To16Char(sLog));

	int lFailed =0;
	for(int i=0; i<lNum*2; ++i) if(TestSeed(lFirst+i/2, i%2!=0)==false) ++lFailed;

	for(int i=0; i<2; ++i)
	{
		bool bOk = gfMaxErrorTime[i] < kfMaxErrorTime;
		if(bOk==false) ++lFailed;
		printf("%s %s were out of place for at most %.2f s\n", bOk ? "PASS" : "FAIL", i==0 ? "drawers" : "doors", gfMaxErrorTime[i]);
	}

	printf("%s, %d of %d checks failed\n", lFailed==0 ? "ALL PASSED" : "FAILED", lFailed, lNum*2+2);
	return lFailed==0 ? 0 : 1;
}