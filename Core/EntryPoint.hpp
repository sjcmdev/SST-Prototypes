#pragma once

#include "App/Application.hpp"

namespace SST
{
	void SetupApplication(Application &application);
}

#ifndef SST_GUI_TEST_MAIN
int main(int argc, char **argv)
{
	return SST::RunApplication(argc, argv, SST::SetupApplication);
}

#endif
