#pragma once

#include "Animation/Palms/PalmPose.h"

namespace PalmKeys
{
	UAnimSequence* Create(UObject* Outer, FName Name, USkeletalMesh* Mesh, int32 Frames, TOptional<FFrameRate> Rate = {});
	bool Write(UAnimSequence& Clip, FName Bone, int32 Frame, const FQuat& Rotation, bool bStatic, bool bTransact = false);
	bool Update(UAnimSequence& Clip, FName Bone, TConstArrayView<FTransform> Keys, bool bTransact);
	bool Save(UAnimSequence& Clip);
}
