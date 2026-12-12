#include "Tools/MakerImport.h"
#include <iostream>

int wmain(int argc, wchar_t **argv)
{
    try
    {
        if (argc != 3)
            throw std::invalid_argument("Usage: HS2MakerImport <source-directory> <initialized-library>");
        hs2::ImportMakerResources(argv[1], argv[2],
                                  [](const hs2::WorkProgress &p)
                                  {
                                      if (!p.Total)
                                          std::cout << p.Message << std::endl;
                                  });
        std::cout << "导入完成。重新打开预览后生效。" << std::endl;
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << std::endl;
        return 1;
    }
}
