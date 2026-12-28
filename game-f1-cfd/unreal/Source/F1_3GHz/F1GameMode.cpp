#include "F1GameMode.h"
#include "F1VehiclePawn.h"

AF1GameMode::AF1GameMode()
{
	DefaultPawnClass = AF1VehiclePawn::StaticClass();
}
