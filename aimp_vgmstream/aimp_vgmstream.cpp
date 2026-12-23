#include "aimp_vgmstream.h"
#include <comdef.h>
#include <string>
#include <locale>
#include <codecvt>
#include <iostream>

std::string WideToUtf8(const wchar_t* wstr)
{
	if (!wstr)
		return std::string();
	std::wstring_convert<std::codecvt_utf8_utf16<wchar_t>, wchar_t> conv;
	return conv.to_bytes(wstr);
}

std::wstring Utf8ToWide(const char* utf8)
{
	if (!utf8) return std::wstring();
	std::wstring_convert<std::codecvt_utf8_utf16<wchar_t>, wchar_t> conv;
	return conv.from_bytes(utf8);
}

struct libstreamfile_t* utf8open(void* user_data, const char* filename)
{
	FILE* file;
	std::wstring str = Utf8ToWide(filename);
	if (_wfopen_s(&file, str.data(), L"rb") != 0)
		return NULL;
	return libstreamfile_open_from_file(file, filename);
}


HRESULT __declspec(dllexport) WINAPI AIMPPluginGetHeader(IAIMPPlugin** Header) 
{
	(*Header) = new Plugin();
	(*Header)->AddRef();
	return S_OK;
}

// Plugin ------------------------------------------------------------------------------------------------------------------------------------------------------------

HRESULT __stdcall Plugin::Initialize(IAIMPCore* Core)
{
	Core->RegisterExtension(IID_IAIMPServiceAudioDecoders, new DecoderExtension(Core));
	Core->RegisterExtension(IID_IAIMPServiceFileFormats, new FileFormatsExtension(Core));
	return S_OK;
}

HRESULT __stdcall Plugin::Finalize()
{
	return S_OK;
}

// DecoderExtension ------------------------------------------------------------------------------------------------------------------------------------------------------------

HRESULT __stdcall DecoderExtension::CreateDecoder(
	IAIMPString* filename, DWORD flags, 
	IAIMPErrorInfo* errorInfo, 
	IAIMPAudioDecoder** decoder)
{
	if (decoder == nullptr)
		return E_POINTER;

	FILE* file; 
	if (_wfopen_s(&file, const_cast<wchar_t*>(filename->GetData()), L"rb") != 0)
		return E_FAIL;

	fseek(file, 0, SEEK_END);
	long fileSize = ftell(file);
	fseek(file, 0, SEEK_SET);

	std::string ansiFileName = WideToUtf8(filename->GetData());
	libstreamfile_t* sf = libstreamfile_open_from_file(file, ansiFileName.data());
	if (!sf)
	{
		fclose(file);
		return E_FAIL;
	}
	sf->open = &utf8open;

	libvgmstream_config_t cfg = {};
	cfg.ignore_loop = true;
	cfg.force_sfmt = LIBVGMSTREAM_SFMT_PCM16;
	libvgmstream_t* vgmstream = libvgmstream_create(sf, 0, &cfg);
	libstreamfile_close(sf); // external SF is not needed after _open
	if (vgmstream == NULL)
	{
		libvgmstream_free(vgmstream);
		return E_FAIL;
	}

	if (vgmstream->format->stream_samples == 0 || vgmstream->format->sample_rate == 0)
	{
		libvgmstream_free(vgmstream);
		return E_FAIL;
	}

	(*decoder) = new Decoder(core, vgmstream, fileSize);
	(*decoder)->AddRef();
	return S_OK;
}

// Decoder ------------------------------------------------------------------------------------------------------------------------------------------------------------

Decoder::Decoder(IAIMPCore* core, libvgmstream_t* stream, INT64 fileSize)
	: CoreBasedObj(core)
{
	this->stream = stream;
	this->bytesPerFrame = stream->format->channels * sizeof(short);
	this->fileSize = fileSize;
}

Decoder::~Decoder()
{
	libvgmstream_free(stream);
}

BOOL __stdcall Decoder::GetFileInfo(IAIMPFileInfo* info)
{
	double duration = (double)stream->format->stream_samples / (double)stream->format->sample_rate;
	double bitrate = stream->format->stream_bitrate;
	info->SetValueAsInt32(AIMP_FILEINFO_PROPID_BITDEPTH, 16);
	info->SetValueAsInt32(AIMP_FILEINFO_PROPID_BITRATE, (int)(bitrate / 1000.0));
	info->SetValueAsInt32(AIMP_FILEINFO_PROPID_CHANNELS, stream->format->channels);
	info->SetValueAsInt32(AIMP_FILEINFO_PROPID_SAMPLERATE, stream->format->sample_rate);
	info->SetValueAsInt64(AIMP_FILEINFO_PROPID_FILESIZE, fileSize);
	info->SetValueAsFloat(AIMP_FILEINFO_PROPID_DURATION, duration);

	char buffer[256];
	libvgmstream_format_describe(stream, buffer, sizeof(buffer));
	_bstr_t buffer_str(buffer);
	IAIMPString* codec = makeString(buffer_str);
	info->SetValueAsObject(AIMP_FILEINFO_PROPID_CODEC, codec);
	if (codec != nullptr) codec->Release();

	return true;
}

BOOL __stdcall Decoder::GetStreamInfo(int* SampleRate, int* Channels, int* SampleFormat)
{
	*SampleRate = stream->format->sample_rate;
	*SampleFormat = AIMP_DECODER_SAMPLEFORMAT_16BIT;
	*Channels = stream->format->channels;
	return true;
}

INT64 __stdcall Decoder::GetAvailableData()
{
	return GetSize() - GetPosition();
}

INT64 __stdcall Decoder::GetSize()
{
	return (INT64)stream->format->stream_samples * bytesPerFrame;
}

INT64 __stdcall Decoder::GetPosition()
{
	return libvgmstream_get_play_position(stream) * bytesPerFrame;
}

BOOL __stdcall Decoder::SetPosition(const INT64 Value)
{
	libvgmstream_seek(stream, Value / (INT64)bytesPerFrame);
	return true;
}

int __stdcall Decoder::Read(void* Buffer, int Count)
{
	int samples = Count / bytesPerFrame;
	if (samples <= 0)
		return 0;
	if (libvgmstream_fill(stream, Buffer, samples) < 0)
		return 0;
	return stream->decoder->buf_bytes;
}
