// This file is part of Cxbe
// SPDX-License-Identifier: GPL-2.0-or-later

// SPDX-FileCopyrightText: 2002-2003 Aaron Robinson <caustik@caustik.com>
// SPDX-FileCopyrightText: 2019 Jannik Vogel
// SPDX-FileCopyrightText: 2021 Stefan Schmidt

#include "Common.h"
#include "Exe.h"
#include "Xbe.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

// program entry point
int main(int argc, char *argv[])
{
    char szErrorMessage[ERROR_LEN + 1] = { 0 };
    char szExeFilename[OPTION_LEN + 1] = { 0 };
    char szXbeFilename[OPTION_LEN + 1] = { 0 };
    char szDumpFilename[OPTION_LEN + 1] = { 0 };
    char szXbeTitle[OPTION_LEN + 1] = "Untitled";
    char szMode[OPTION_LEN + 1] = "retail";
    char szLogo[OPTION_LEN + 1] = "";
    char szDebugPath[OPTION_LEN + 1] = "";
    char szTitleId[OPTION_LEN + 1] = "";
    char szLimit64MB[OPTION_LEN + 1] = "yes";
    char szTitleVersion[OPTION_LEN + 1] = "";
    uint32 titleId = 0xFFFF0002;
    uint32 titleVersion = 0;
    bool bRetail;
    bool bLimit64MB;

    const char *program = argv[0];
    const char *program_desc = "CXBE EXE to XBE (win32 to Xbox) Relinker (Version: " VERSION ")";
    Option options[] = {
        { szExeFilename, NULL, "exefile" },         { szXbeFilename, "OUT", "filename" },
        { szDumpFilename, "DUMPINFO", "filename" }, { szXbeTitle, "TITLE", "title" },
        { szMode, "MODE", "{debug|retail}" },       { szLogo, "LOGO", "filename" },
        { szDebugPath, "DEBUGPATH", "path" },       { szTitleId, "TITLEID", "{XX-NNN|hex}" },
        { szLimit64MB, "LIMIT64MB", "{yes|no}" },   { szTitleVersion, "TITLEVERSION", "number" },
        { NULL }
    };

    if(ParseOptions(argv, argc, options, szErrorMessage))
    {
        goto cleanup;
    }

    if(CompareString(szMode, "RETAIL"))
        bRetail = true;
    else if(CompareString(szMode, "DEBUG"))
        bRetail = false;
    else
    {
        strncpy(szErrorMessage, "invalid MODE", ERROR_LEN);
        goto cleanup;
    }

    // yes: the kernel keeps the title to 64 MB on a 128 MB console; no: the title may use all of it
    if(CompareString(szLimit64MB, "YES"))
        bLimit64MB = true;
    else if(CompareString(szLimit64MB, "NO"))
        bLimit64MB = false;
    else
    {
        strncpy(szErrorMessage, "invalid LIMIT64MB", ERROR_LEN);
        goto cleanup;
    }

    // a title ID is two letters and a number ("XO-001": 'O' 'X' in the high half, 1 in the low half) or eight hex digits
    if(szTitleId[0] != '\0')
    {
        char letters[2];
        unsigned int number;
        char end;
        if(sscanf(szTitleId, "%c%c-%u%c", &letters[0], &letters[1], &number, &end) == 3 && number <= 0xFFFF)
            titleId = ((uint32)(unsigned char)letters[0] << 24) | ((uint32)(unsigned char)letters[1] << 16) | number;
        else if(sscanf(szTitleId, "%x%c", &number, &end) == 1)
            titleId = number;
        else
        {
            strncpy(szErrorMessage, "invalid TITLEID", ERROR_LEN);
            goto cleanup;
        }
    }

    // a title version is a number of 32 bits, decimal or hexadecimal ("3", "0x00010002")
    if(szTitleVersion[0] != '\0')
    {
        char *end = nullptr;
        errno = 0;
        unsigned long long number = strtoull(szTitleVersion, &end, 0);
        if(errno != 0 || end == szTitleVersion || *end != '\0' || szTitleVersion[0] == '-' || number > 0xFFFFFFFFull)
        {
            strncpy(szErrorMessage, "invalid TITLEVERSION", ERROR_LEN);
            goto cleanup;
        }
        titleVersion = (uint32)number;
    }

    if(strlen(szXbeTitle) > 40)
    {
        printf("WARNING: Title too long, trimming\n");
        szXbeTitle[40] = '\0';
    }

    // verify we received the required parameters
    if(szExeFilename[0] == '\0')
    {
        ShowUsage(program, program_desc, options);
        return 1;
    }

    // if we don't have an Xbe filename, generate one from szExeFilename
    if(szXbeFilename[0] == '\0')
    {
        if(GenerateFilename(szXbeFilename, ".xbe", szExeFilename, ".exe"))
        {
            strncpy(szErrorMessage, "Unable to generate Exe Path", ERROR_LEN);
            goto cleanup;
        }
    }

    // open and convert Exe file
    {
        Exe *ExeFile = new Exe(szExeFilename);

        if(ExeFile->GetError() != 0)
        {
            strncpy(szErrorMessage, ExeFile->GetError(), ERROR_LEN);
            goto cleanup;
        }

        std::vector<uint08> logo;
        std::vector<uint08> *LogoPtr = nullptr;
        if(szLogo[0] != '\0')
        {
            logo = pgmToLogoBitmap(szLogo);
            logo = Xbe::ImageToLogoBitmap(logo);
            LogoPtr = &logo;
        }

        Xbe *XbeFile = new Xbe(ExeFile, szXbeTitle, titleId, bRetail, LogoPtr, szDebugPath, bLimit64MB, titleVersion);

        if(XbeFile->GetError() != 0)
        {
            strncpy(szErrorMessage, XbeFile->GetError(), ERROR_LEN);
            goto cleanup;
        }

        if(szDumpFilename[0] != 0)
        {
            FILE *outfile = fopen(szDumpFilename, "wt");
            XbeFile->DumpInformation(outfile);
            fclose(outfile);

            if(XbeFile->GetError() != 0)
            {
                if(XbeFile->IsFatal())
                {
                    strncpy(szErrorMessage, XbeFile->GetError(), ERROR_LEN);
                    goto cleanup;
                }
                else
                {
                    printf("DUMPINFO -> Warning: %s\n", XbeFile->GetError());
                    XbeFile->ClearError();
                }
            }
        }

        XbeFile->Export(szXbeFilename);

        if(XbeFile->GetError() != 0)
        {
            strncpy(szErrorMessage, XbeFile->GetError(), ERROR_LEN);
            goto cleanup;
        }
    }

cleanup:

    if(szErrorMessage[0] != 0)
    {
        ShowUsage(program, program_desc, options);

        printf("\n");
        printf(" *  Error : %s\n", szErrorMessage);

        return 1;
    }

    return 0;
}
