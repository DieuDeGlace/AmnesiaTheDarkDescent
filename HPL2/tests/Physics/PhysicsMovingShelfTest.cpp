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

//Physics test: books and bottles that have come to rest on a shelf must move along when the shelf moves, like on a secret door.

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

//-----------------------------------------------------------------------

struct cMove
{
	const char *msName;
	cVector3f mvVelocity;
	cVector3f mvAngularVelocity;
};

static bool TestMove(const cMove& aMove)
{
	cLowLevelPhysicsNewton physics;
	iPhysicsWorld *pWorld = physics.CreateWorld();
	pWorld->SetGravity(cVector3f(0,-9.8f,0));
	pWorld->SetMaxTimeStep(kfTimeStep);
	pWorld->SetAccuracyLevel(ePhysicsAccuracy_Medium);

	iPhysicsMaterial *pWoodMat = pWorld->CreateMaterial("Wood");
	pWoodMat->SetStaticFriction(0.6f);
	pWoodMat->SetKineticFriction(0.5f);

	const cVector3f vStart(8, 1, -25);
	iPhysicsBody *pShelf = pWorld->CreateBody("Shelf", pWorld->CreateBoxShape(cVector3f(1.5f,0.1f,0.5f), NULL));
	pShelf->SetMass(0);
	pShelf->SetMaterial(pWoodMat);
	pShelf->SetPosition(vStart);

	iPhysicsBody *pBook = pWorld->CreateBody("Book", pWorld->CreateBoxShape(cVector3f(0.2f,0.06f,0.15f), NULL));
	pBook->SetMass(1);
	pBook->SetLinearDamping(0.1f);
	pBook->SetAngularDamping(0.1f);
	pBook->SetMaterial(pWoodMat);
	pBook->SetPosition(vStart + cVector3f(0.4f,0.09f,0));

	////////////////////////////
	// Let the book fall asleep
	for(int i=0; i<600; ++i) pWorld->Update(kfTimeStep);
	const bool bAsleep = pBook->GetEnabled()==false;
	const cVector3f vLocalBefore = cMath::MatrixMul(cMath::MatrixInverse(pShelf->GetLocalMatrix()), pBook->GetLocalPosition());

	////////////////////////////
	// Move the shelf for two seconds, same as iLuxProp::UpdateMoving
	for(int i=0; i<120; ++i)
	{
		const float fSpeed = cMath::Min(i / 30.0f, 1.0f);
		pShelf->StaticLinearMove(aMove.mvVelocity * fSpeed);
		pShelf->StaticAngularMove(aMove.mvAngularVelocity * fSpeed);
		pWorld->Update(kfTimeStep);
	}
	for(int i=0; i<60; ++i) pWorld->Update(kfTimeStep);

	const cVector3f vLocalAfter = cMath::MatrixMul(cMath::MatrixInverse(pShelf->GetLocalMatrix()), pBook->GetLocalPosition());
	const float fSlide = cMath::Vector3Dist(vLocalBefore, vLocalAfter);
	const bool bOk = bAsleep && fSlide < 0.1f;
	printf("%s %s: asleep before %d, shelf moved %.2f m, book slid %.3f m on it\n", bOk ? "PASS" : "FAIL", aMove.msName, bAsleep ? 1 : 0,
			cMath::Vector3Dist(vStart, pShelf->GetLocalPosition()), fSlide);

	hplDelete(pWorld);
	return bOk;
}

//-----------------------------------------------------------------------

int main(int argc, char *argv[])
{
	SetLogFile(_W("physics_moving_shelf_test.log"));

	const cMove vMoves[] = {
		{"sideways",	cVector3f(0.5f,0,0),	0},
		{"down",		cVector3f(0,-0.4f,0),	0},
		{"up",			cVector3f(0,0.4f,0),	0},
		{"turning",		0,						cVector3f(0,0.6f,0)},
	};

	bool bAllOk = true;
	for(size_t i=0; i<sizeof(vMoves)/sizeof(vMoves[0]); ++i)
	{
		if(TestMove(vMoves[i])==false) bAllOk = false;
	}

	printf("%s\n", bAllOk ? "ALL PASSED" : "FAILED");
	return bAllOk ? 0 : 1;
}