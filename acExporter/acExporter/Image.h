/************************************************* *
** Copyright(c) 2021 -- Camshaft Software PTY LTD
************************************************** */

#pragma once

#include "acExporter.h"

#include <string>
#include <vector>

class AuExpImage
{
public:

	static void SaveImageFile(const AuCarExpTexture* texture, const wchar_t* dir);

	//AC wants its car preview as a JPEG at a fixed name, not as whatever the render
	//target happened to be called, so this one takes the full path from the caller.
	static void SavePreviewFile(const AuCarExpTexture* texture, const wchar_t* fullFilename);

	//The 48x48 swatch AC shows beside a skin's name. Real ones are a colour chip rather
	//than a shrunken photo, so this samples the body colour out of the preview render.
	static void SaveLiveryFile(const AuCarExpTexture* texture, const wchar_t* fullFilename);

	//The brand badge, 128x128. Automation has no marque artwork of any kind, so this is
	//drawn: the car's own colour with the manufacturer's initials over it.
	static void SaveBadgeFile(const AuCarExpTexture* texture, const wchar_t* fullFilename,
		const wchar_t* brand);

	//Average colour of the middle of the preview, where the car is. Public because the
	//model writer paints the placeholder body with it too.
	static bool SampleBodyColour(const AuCarExpTexture* texture,
		unsigned char& r, unsigned char& g, unsigned char& b);

	//One byte a pixel, written out as a grey PNG. For the ground shadows, which are the
	//only images the exporter draws itself rather than receiving from Automation.
	static void SaveGreyPNG(const wchar_t* fullFilename, const unsigned char* grey,
		unsigned int width, unsigned int height);

	//WHAT FAILED TO SAVE, for the geometry report.
	//
	//These writers used to answer a failed save with a modal MessageBox - in the middle of
	//an export, once for every image, with no owner window, so it could sit behind Automation
	//and leave the game looking hung. A full disk meant a stack of them. It also printed
	//GetLastError(), which has nothing to do with the GDI+ status that actually failed.
	//
	//Now a failure is recorded and the export carries on. The list is cleared when an export
	//starts, and everything written before the report opens - the previews, the livery, the
	//badge, the ground shadows - is in it.
	static const std::vector<std::wstring>& Failures();
	static void ClearFailures();

private:

	static void RecordFailure(const wchar_t* fullFilename, const wchar_t* what, int status);

	//swapRedBlue for the A8B8G8R8 formats: GDI+'s 32bpp ARGB bitmap holds its bytes as
	//B,G,R,A, so copying those words in unaltered writes red and blue the wrong way round
	static void SaveBufferToPNG(const wchar_t* fullFilename, const void* srcBuffer, unsigned int width, unsigned int height, unsigned int pitch, bool swapRedBlue = false);
	static void SaveBufferToJPEG(const wchar_t* fullFilename, const void* srcBuffer, unsigned int width, unsigned int height, unsigned int pitch, unsigned int quality);
	static void SaveBufferToDDS(const wchar_t* fullFilename, const AuCarExpTexture* texture);
};