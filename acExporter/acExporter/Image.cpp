/************************************************* *
** Copyright(c) 2021 -- Camshaft Software PTY LTD
************************************************** */


#include "stdafx.h"

#include "DDSHeader.h"

#include <objidl.h>
#include <gdiplus.h>
#include <strsafe.h>
#include <Shlwapi.h>
#pragma comment(lib,"gdiplus.lib")

#include <cwctype>
#include <vector>

//Defined further down, but the badge and livery writers below need it
int GetEncoderClsid(const WCHAR* format, CLSID* pClsid);

//A function-local static, so the list exists before anything records into it however the
//DLL's statics happen to be initialised.
static std::vector<std::wstring>& FailureList()
{
	static std::vector<std::wstring> list;
	return list;
}

const std::vector<std::wstring>& AuExpImage::Failures()
{
	return FailureList();
}

void AuExpImage::ClearFailures()
{
	FailureList().clear();
}

void AuExpImage::RecordFailure(const wchar_t* fullFilename, const wchar_t* what, int status)
{
	std::wstring line = what;

	if (status >= 0)
	{
		line += L" (GDI+ status " + std::to_wstring(status) + L")";
	}

	line += L": ";
	line += fullFilename ? fullFilename : L"(no file name)";

	FailureList().push_back(line);
}






void AuExpImage::SaveImageFile(const AuCarExpTexture* texture, const wchar_t* dir)
{
	std::wstring filename = dir;
	filename += L"\\";

	filename += texture->GetName();

	switch (texture->GetFormat())
	{
	//case AuCarExpPixelFormat_Unknown:
	case AuCarExpPixelFormat_A8R8G8B8:
	case AuCarExpPixelFormat_X8R8G8B8:
	case AuCarExpPixelFormat_A8B8G8R8:
	case AuCarExpPixelFormat_X8B8G8R8:
	case AuCarExpPixelFormat_GreyScale:
		filename += L".png";
		SaveBufferToPNG(filename.c_str(), texture->GetPixelBuffer(), texture->GetWidth(), texture->GetHeight(), texture->GetPitch(),
			texture->GetFormat() == AuCarExpPixelFormat_A8B8G8R8
			|| texture->GetFormat() == AuCarExpPixelFormat_X8B8G8R8);
		break;

	case AuCarExpPixelFormat_DXT1:
	case AuCarExpPixelFormat_DXT2:
	case AuCarExpPixelFormat_DXT3:
	case AuCarExpPixelFormat_DXT4:
	case AuCarExpPixelFormat_DXT5:
	case AuCarExpPixelFormat_BC4:
	case AuCarExpPixelFormat_BC5:
		filename += L".dds";
		SaveBufferToDDS(filename.c_str(), texture);
		break;
	}
}




//The preview is the one image AC cares about, and it wants it as ui\preview.jpg. The
//pixels arrive in the same layout as any other texture, so only the encoder differs.
void AuExpImage::SavePreviewFile(const AuCarExpTexture* texture, const wchar_t* fullFilename)
{
	if (!texture || !fullFilename)
	{
		return;
	}

	switch (texture->GetFormat())
	{
	case AuCarExpPixelFormat_A8R8G8B8:
	case AuCarExpPixelFormat_X8R8G8B8:
	case AuCarExpPixelFormat_A8B8G8R8:
	case AuCarExpPixelFormat_X8B8G8R8:
	case AuCarExpPixelFormat_GreyScale:
		SaveBufferToJPEG(fullFilename, texture->GetPixelBuffer(), texture->GetWidth(), texture->GetHeight(), texture->GetPitch(), 92);
		break;

	default:
		//A compressed render target is not something we can hand to the JPEG encoder,
		//and a broken preview is better skipped than written as garbage.
		break;
	}
}


//Averages the middle of the preview render. The camera frames the car the same way every
//time, so the centre band is bodywork rather than the backdrop - a crude sample, but it
//reliably comes back with the colour the car was painted.
bool AuExpImage::SampleBodyColour(const AuCarExpTexture* texture,
	unsigned char& outR, unsigned char& outG, unsigned char& outB)
{
	outR = 128; outG = 128; outB = 128;

	if (!texture || !texture->GetPixelBuffer())
	{
		return false;
	}

	const unsigned int width = texture->GetWidth();
	const unsigned int height = texture->GetHeight();
	const unsigned int pitch = texture->GetPitch();

	if (width == 0 || height == 0 || pitch < width * 4)
	{
		return false;
	}

	const unsigned int x0 = width * 35 / 100, x1 = width * 65 / 100;
	const unsigned int y0 = height * 45 / 100, y1 = height * 72 / 100;

	const unsigned int* pixels = (const unsigned int*)texture->GetPixelBuffer();

	unsigned long long r = 0, g = 0, b = 0, count = 0;

	for (unsigned int y = y0; y < y1; y++)
	{
		for (unsigned int x = x0; x < x1; x++)
		{
			const unsigned int pixel = pixels[y * pitch / 4 + x];

			r += (pixel >> 16) & 0xFF;
			g += (pixel >> 8) & 0xFF;
			b += pixel & 0xFF;
			count++;
		}
	}

	if (count == 0)
	{
		return false;
	}

	outR = (unsigned char)(r / count);
	outG = (unsigned char)(g / count);
	outB = (unsigned char)(b / count);

	return true;
}


void AuExpImage::SaveLiveryFile(const AuCarExpTexture* texture, const wchar_t* fullFilename)
{
	unsigned char r, g, b;
	SampleBodyColour(texture, r, g, b);

	Gdiplus::GdiplusStartupInput si;
	ULONG_PTR token;
	Gdiplus::GdiplusStartup(&token, &si, 0);

	CLSID clsid;

	if (GetEncoderClsid(L"image/png", &clsid) >= 0)
	{
		Gdiplus::Bitmap bitmap(48, 48, PixelFormat32bppARGB);
		Gdiplus::Graphics graphics(&bitmap);

		graphics.Clear(Gdiplus::Color(255, r, g, b));

		//A soft highlight down the left, so the chip reads as paint rather than a flat fill
		Gdiplus::LinearGradientBrush sheen(Gdiplus::Rect(0, 0, 48, 48),
			Gdiplus::Color(60, 255, 255, 255), Gdiplus::Color(40, 0, 0, 0),
			Gdiplus::LinearGradientModeForwardDiagonal);

		graphics.FillRectangle(&sheen, 0, 0, 48, 48);

		const Gdiplus::Status saved = bitmap.Save(fullFilename, &clsid, nullptr);

		if (saved != Gdiplus::Ok)
		{
			RecordFailure(fullFilename, L"could not encode or write the file", (int)saved);
		}
	}

	Gdiplus::GdiplusShutdown(token);
}


void AuExpImage::SaveBadgeFile(const AuCarExpTexture* texture, const wchar_t* fullFilename,
	const wchar_t* brand)
{
	unsigned char r, g, b;
	SampleBodyColour(texture, r, g, b);

	//Up to two initials, so "Djadania" badges as D and a two-word marque gets both
	wchar_t initials[3] = { 0, 0, 0 };

	if (brand)
	{
		int found = 0;
		bool atWordStart = true;

		for (const wchar_t* c = brand; *c && found < 2; c++)
		{
			if (*c == L' ' || *c == L'-' || *c == L'_')
			{
				atWordStart = true;
			}
			else
			{
				if (atWordStart)
				{
					initials[found++] = (wchar_t)towupper(*c);
				}

				atWordStart = false;
			}
		}
	}

	if (initials[0] == 0)
	{
		initials[0] = L'A';
	}

	Gdiplus::GdiplusStartupInput si;
	ULONG_PTR token;
	Gdiplus::GdiplusStartup(&token, &si, 0);

	CLSID clsid;

	if (GetEncoderClsid(L"image/png", &clsid) >= 0)
	{
		Gdiplus::Bitmap bitmap(128, 128, PixelFormat32bppARGB);
		Gdiplus::Graphics graphics(&bitmap);

		graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
		graphics.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
		graphics.Clear(Gdiplus::Color(0, 0, 0, 0));

		//A disc in the car's colour with a thin rim, which is what most marques are
		Gdiplus::SolidBrush body(Gdiplus::Color(255, r, g, b));
		graphics.FillEllipse(&body, 4, 4, 120, 120);

		Gdiplus::Pen rim(Gdiplus::Color(255, 245, 245, 245), 5.0f);
		graphics.DrawEllipse(&rim, 6, 6, 116, 116);

		//White initials unless the paint is pale, in which case near-black reads better
		const int luminance = (r * 299 + g * 587 + b * 114) / 1000;

		Gdiplus::SolidBrush ink(luminance > 150
			? Gdiplus::Color(255, 25, 25, 25)
			: Gdiplus::Color(255, 250, 250, 250));

		Gdiplus::FontFamily family(L"Arial");
		Gdiplus::Font font(&family, initials[1] ? 46.0f : 62.0f, Gdiplus::FontStyleBold,
			Gdiplus::UnitPixel);

		Gdiplus::StringFormat format;
		format.SetAlignment(Gdiplus::StringAlignmentCenter);
		format.SetLineAlignment(Gdiplus::StringAlignmentCenter);

		//WHERE THE LETTER ACTUALLY LANDS, MEASURED, BECAUSE CENTERED DOES NOT MEAN CENTERED.
		//
		//StringAlignmentCenter above centres the LINE BOX - ascent plus descent plus line
		//gap - and not the letter. A capital fills the ascent and none of the descender, so
		//it rides up: measured across every exported logo.png, the D sat exactly 4 px high
		//in a 128 px badge, every time, while being horizontally perfect.
		//
		//No fixed nudge fixes it, because the error is a property of the glyphs. Rendering
		//each through the same font and format and measuring the ink:
		//
		//    "D"    0.0, +4.0        "W"   -0.5, +4.0
		//    "DK"  -1.5, +2.0        "I"   -1.0, +4.0
		//
		//Two initials need half the correction one does, since a wider string changes which
		//parts of the line box are occupied. So the position is measured rather than derived:
		//draw once into a scratch bitmap, find the ink, and offset the real draw by whatever
		//it takes to centre it. That is exact for any letter in any font, and it leaves the
		//actual rendering alone - same DrawString, same grid-fit hinting, same look, just in
		//the right place.
		//
		//The glyph OUTLINE was tried first, via GraphicsPath and GetBounds, and it is not
		//exact: those bounds include the curves' control points, which overshoot the ink on
		//a round letter and left the D about a pixel low.
		float dx = 0.0f, dy = 0.0f;

		{
			Gdiplus::Bitmap probe(128, 128, PixelFormat32bppARGB);
			Gdiplus::Graphics probeGraphics(&probe);

			probeGraphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
			probeGraphics.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
			probeGraphics.Clear(Gdiplus::Color(0, 0, 0, 0));

			Gdiplus::SolidBrush probeInk(Gdiplus::Color(255, 255, 255, 255));

			probeGraphics.DrawString(initials, -1, &font,
				Gdiplus::RectF(0.0f, 0.0f, 128.0f, 128.0f), &format, &probeInk);

			Gdiplus::BitmapData bits;
			Gdiplus::Rect whole(0, 0, 128, 128);

			if (probe.LockBits(&whole, Gdiplus::ImageLockModeRead, PixelFormat32bppARGB, &bits)
				== Gdiplus::Ok)
			{
				int minX = 128, maxX = -1, minY = 128, maxY = -1;

				for (int y = 0; y < 128; y++)
				{
					const unsigned char* row =
						(const unsigned char*)bits.Scan0 + (size_t)y * bits.Stride;

					for (int x = 0; x < 128; x++)
					{
						//Alpha, not colour - the ink is white on nothing here, and a
						//threshold of 8 ignores the faintest antialiasing without cutting
						//into the glyph.
						if (row[x * 4 + 3] > 8)
						{
							if (x < minX) { minX = x; }
							if (x > maxX) { maxX = x; }
							if (y < minY) { minY = y; }
							if (y > maxY) { maxY = y; }
						}
					}
				}

				probe.UnlockBits(&bits);

				//Ink covering pixels minX..maxX spans [minX, maxX + 1) in the continuous
				//coordinates DrawString works in, so its centre is half of their sum plus
				//one - not the average of the two indices.
				if (maxX >= minX && maxY >= minY)
				{
					dx = 64.0f - (minX + maxX + 1) * 0.5f;
					dy = 64.0f - (minY + maxY + 1) * 0.5f;
				}
			}
		}

		graphics.DrawString(initials, -1, &font,
			Gdiplus::RectF(dx, dy, 128.0f, 128.0f), &format, &ink);

		const Gdiplus::Status saved = bitmap.Save(fullFilename, &clsid, nullptr);

		if (saved != Gdiplus::Ok)
		{
			RecordFailure(fullFilename, L"could not encode or write the file", (int)saved);
		}
	}

	Gdiplus::GdiplusShutdown(token);
}


int GetEncoderClsid(const WCHAR* format, CLSID* pClsid)
{
	UINT  num = 0;          // number of image encoders
	UINT  size = 0;         // size of the image encoder array in bytes

	Gdiplus::ImageCodecInfo* pImageCodecInfo = NULL;

	Gdiplus::GetImageEncodersSize(&num, &size);
	if (size == 0)
		return -1;  // Failure

	pImageCodecInfo = (Gdiplus::ImageCodecInfo*)(malloc(size));
	if (pImageCodecInfo == NULL)
		return -1;  // Failure

	Gdiplus::GetImageEncoders(num, size, pImageCodecInfo);

	for (UINT j = 0; j < num; ++j)
	{
		if (wcscmp(pImageCodecInfo[j].MimeType, format) == 0)
		{
			*pClsid = pImageCodecInfo[j].Clsid;
			free(pImageCodecInfo);
			return j;  // Success
		}
	}

	free(pImageCodecInfo);
	return -1;  // Failure
}

//Grey in, PNG out. The shadow textures are single channel by nature, and every one of
//AC's own is a grey image with its alpha left at 255, so the expansion is to BGRA rather
//than to anything cleverer.
void AuExpImage::SaveGreyPNG(const wchar_t* fullFilename, const unsigned char* grey,
	unsigned int width, unsigned int height)
{
	if (!fullFilename || !grey || width == 0 || height == 0)
	{
		return;
	}

	std::vector<unsigned char> bgra((size_t)width * height * 4);

	for (size_t p = 0; p < (size_t)width * height; p++)
	{
		bgra[p * 4 + 0] = grey[p];
		bgra[p * 4 + 1] = grey[p];
		bgra[p * 4 + 2] = grey[p];
		bgra[p * 4 + 3] = 255;
	}

	SaveBufferToPNG(fullFilename, bgra.data(), width, height, width * 4);
}


void AuExpImage::SaveBufferToPNG(const wchar_t* fullFilename, const void* srcBuffer, unsigned int width, unsigned int height, unsigned int pitch, bool swapRedBlue)
{
	if (!srcBuffer || width == 0 || height == 0)
	{
		RecordFailure(fullFilename, L"no pixels to write", -1);
		return;
	}

	// initialize gdiplus
	Gdiplus::GdiplusStartupInput si;
	ULONG_PTR token;
	Gdiplus::GdiplusStartup(&token, &si, 0);

	//file format information. Unchecked, this left clsid uninitialised for Save to use.
	CLSID clsid;

	if (GetEncoderClsid(L"image/png", &clsid) < 0)
	{
		RecordFailure(fullFilename, L"no PNG encoder on this system", -1);
		Gdiplus::GdiplusShutdown(token);
		return;
	}

	Gdiplus::Bitmap* bitmap = new Gdiplus::Bitmap(width, height, PixelFormat32bppARGB);

	if (bitmap->GetLastStatus() != Gdiplus::Ok)
	{
		RecordFailure(fullFilename, L"could not create the bitmap", (int)bitmap->GetLastStatus());
		delete bitmap;
		Gdiplus::GdiplusShutdown(token);
		return;
	}

	Gdiplus::BitmapData bitmapData;
	Gdiplus::Rect rect(0, 0, width, height);

	//CHECKED, AND THIS ONE COULD CRASH AUTOMATION. The loop below writes straight through
	//Scan0, which LockBits only fills in when it succeeds - so a failed lock sent every pixel
	//through an uninitialised pointer, an access violation in the game's own process.
	const Gdiplus::Status locked =
		bitmap->LockBits(&rect, Gdiplus::ImageLockModeWrite, PixelFormat32bppARGB, &bitmapData);

	if (locked != Gdiplus::Ok)
	{
		RecordFailure(fullFilename, L"could not lock the bitmap's pixels", (int)locked);
		delete bitmap;
		Gdiplus::GdiplusShutdown(token);
		return;
	}

	unsigned int* destPixels = (unsigned int*)bitmapData.Scan0;

	if (pitch == width)
	{
		//greyscale texture:
		unsigned char* srcPixels = (unsigned char*)srcBuffer;

		for (int y = 0; y < (int)height; y++)
		{
			for (int x = 0; x < (int)width; x++)
			{
				unsigned char pixel = srcPixels[y * width + x];
				destPixels[y * bitmapData.Stride / 4 + x] = ((pixel << 24) | (pixel << 16) | (pixel << 8) | (pixel));
			}
		}
	}
	else
	{
		unsigned int* srcPixels = (unsigned int*)srcBuffer;

		for (int y = 0; y < (int)height; y++)
		{
			for (int x = 0; x < (int)width; x++)
			{
				unsigned int pixel = srcPixels[y * pitch / 4 + x];

				//An A8B8G8R8 word is 0xAABBGGRR, but GDI+ reads 0xAARRGGBB. Left alone,
				//the stamp map's layers came out with red and blue exchanged - which made
				//the body's layer look like a single oval and cost a round of wrong
				//conclusions about which channel a layer lives in.
				if (swapRedBlue)
				{
					pixel = (pixel & 0xFF00FF00)
						| ((pixel & 0x00FF0000) >> 16)
						| ((pixel & 0x000000FF) << 16);
				}

				destPixels[y * bitmapData.Stride / 4 + x] = pixel;
			}
		}
	}

	bitmap->UnlockBits(&bitmapData);

	//save to file:
	Gdiplus::Status saveStatus = bitmap->Save(fullFilename, &clsid, NULL);

	if (saveStatus != Gdiplus::Ok)
	{
		RecordFailure(fullFilename, L"could not encode or write the file", (int)saveStatus);
	}


	delete bitmap;

	Gdiplus::GdiplusShutdown(token);
}

//Same pixel copy as the PNG path, but through the JPEG encoder with an explicit quality.
//AC reads previews straight off disk every time the car list is drawn, so a 4 MB PNG is
//a real cost where a 200 KB JPEG is not.
void AuExpImage::SaveBufferToJPEG(const wchar_t* fullFilename, const void* srcBuffer, unsigned int width, unsigned int height, unsigned int pitch, unsigned int quality)
{
	if (!srcBuffer || width == 0 || height == 0)
	{
		RecordFailure(fullFilename, L"no pixels to write", -1);
		return;
	}

	Gdiplus::GdiplusStartupInput si;
	ULONG_PTR token;
	Gdiplus::GdiplusStartup(&token, &si, 0);

	CLSID clsid;

	if (GetEncoderClsid(L"image/jpeg", &clsid) < 0)
	{
		RecordFailure(fullFilename, L"no JPEG encoder on this system", -1);
		Gdiplus::GdiplusShutdown(token);
		return;
	}

	Gdiplus::Bitmap* bitmap = new Gdiplus::Bitmap(width, height, PixelFormat32bppARGB);

	if (bitmap->GetLastStatus() != Gdiplus::Ok)
	{
		RecordFailure(fullFilename, L"could not create the bitmap", (int)bitmap->GetLastStatus());
		delete bitmap;
		Gdiplus::GdiplusShutdown(token);
		return;
	}

	Gdiplus::BitmapData bitmapData;
	Gdiplus::Rect rect(0, 0, width, height);

	//Checked for the same reason as the PNG writer: a failed lock leaves Scan0 uninitialised
	//and the loop below writes through it.
	const Gdiplus::Status locked =
		bitmap->LockBits(&rect, Gdiplus::ImageLockModeWrite, PixelFormat32bppARGB, &bitmapData);

	if (locked != Gdiplus::Ok)
	{
		RecordFailure(fullFilename, L"could not lock the bitmap's pixels", (int)locked);
		delete bitmap;
		Gdiplus::GdiplusShutdown(token);
		return;
	}

	unsigned int* destPixels = (unsigned int*)bitmapData.Scan0;

	if (pitch == width)
	{
		//greyscale texture:
		unsigned char* srcPixels = (unsigned char*)srcBuffer;

		for (int y = 0; y < (int)height; y++)
		{
			for (int x = 0; x < (int)width; x++)
			{
				unsigned char pixel = srcPixels[y * width + x];
				destPixels[y * bitmapData.Stride / 4 + x] = ((pixel << 24) | (pixel << 16) | (pixel << 8) | (pixel));
			}
		}
	}
	else
	{
		unsigned int* srcPixels = (unsigned int*)srcBuffer;

		for (int y = 0; y < (int)height; y++)
		{
			for (int x = 0; x < (int)width; x++)
			{
				//JPEG has no alpha channel. Forcing it opaque stops a transparent
				//background being encoded as black.
				destPixels[y * bitmapData.Stride / 4 + x] = srcPixels[y * pitch / 4 + x] | 0xFF000000;
			}
		}
	}

	bitmap->UnlockBits(&bitmapData);

	//Quality is passed to the encoder as a parameter block rather than an argument
	ULONG qualityValue = quality;

	Gdiplus::EncoderParameters encoderParams;
	encoderParams.Count = 1;
	encoderParams.Parameter[0].Guid = Gdiplus::EncoderQuality;
	encoderParams.Parameter[0].Type = Gdiplus::EncoderParameterValueTypeLong;
	encoderParams.Parameter[0].NumberOfValues = 1;
	encoderParams.Parameter[0].Value = &qualityValue;

	const Gdiplus::Status saved = bitmap->Save(fullFilename, &clsid, &encoderParams);

	if (saved != Gdiplus::Ok)
	{
		RecordFailure(fullFilename, L"could not encode or write the file", (int)saved);
	}

	delete bitmap;

	Gdiplus::GdiplusShutdown(token);
}

void AuExpImage::SaveBufferToDDS(const wchar_t* fullFilename, const AuCarExpTexture* texture)
{
	FILE* file = nullptr;
	errno_t err = _wfopen_s(&file, fullFilename, L"wb");

	if (file)
	{
		//file header:
		DDSHeader header(texture);

		fwrite(&header, sizeof(DDSHeader), 1, file);

		if (header.NeedsExtendedHeader())
		{
			DDSHeaderExtended headerExtended(texture);
			fwrite(&headerExtended, sizeof(DDSHeaderExtended), 1, file);
		}


		//pixel data:
		fwrite(texture->GetPixelBuffer(), texture->GetBufferSize(), 1, file);

		//additional mips:
		for (unsigned int i = 0; i < texture->GetAdditionalMipCount(); i++)
		{
			if (texture->GetAdditionalMipMap(i))
			{
				fwrite(texture->GetAdditionalMipMap(i)->GetPixelBuffer(), texture->GetAdditionalMipMap(i)->GetBufferSize(), 1, file);
			}
		}

		fclose(file);
	}
}