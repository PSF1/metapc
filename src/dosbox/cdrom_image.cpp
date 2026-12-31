/*
 *  Copyright (C) 2002-2015  The DOSBox Team
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA 02111-1307, USA.
 */

/* Modified for use with PCem by bit */

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <limits.h> //GCC 2.95
#include <sstream>
#include <vector>
#include <sys/stat.h>
#include "dosbox/cdrom.h"

#if !defined(WIN32)
#include <libgen.h>
#else
#include <string.h>
#endif

using namespace std;

#define MAX_LINE_LENGTH 512
#define MAX_FILENAME_LENGTH 256
#define CROSS_LEN 512

#define safe_strncpy(a, b, n) do { strncpy((a),(b),(n)-1); (a)[(n)-1] = 0; } while (0)

CDROM_Interface_Image::BinaryFile::BinaryFile(const char *filename, bool &error) {
	file = new ifstream(filename, ios::in | ios::binary);
	error = (file == NULL) || (file->fail());
}

CDROM_Interface_Image::BinaryFile::~BinaryFile() {
	delete file;
}

bool CDROM_Interface_Image::BinaryFile::read(Bit8u *buffer, int64_t seek, int count) {
	file->clear();
	file->seekg((streamoff)seek, ios::beg);
	file->read((char *)buffer, count);
	return !(file->fail());
}

int64_t CDROM_Interface_Image::BinaryFile::getLength() {
	file->clear();
	file->seekg(0, ios::end);
	int64_t length = (int64_t)file->tellg();
	if (file->fail())
		return -1;
	return length;
}

CDROM_Interface_Image::CDROM_Interface_Image() : sheetSession(1) {
}

CDROM_Interface_Image::~CDROM_Interface_Image() {
	ClearTracks();
}

void CDROM_Interface_Image::InitNewMedia() {
}

bool CDROM_Interface_Image::SetDevice(char *path, int forceCD) {
	if (LoadCueSheet(path))
		return true;
	ClearTracks(); // not a cue sheet, or a wrong one: close the files it opened
	if (LoadIsoFile(path))
		return true;

	// print error message on dosbox console
	//printf("Could not load image file: %s\n", path);
	return false;
}

bool CDROM_Interface_Image::GetUPC(unsigned char &attr, char *upc) {
	attr = 0;
	strcpy(upc, this->mcn.c_str());
	return true;
}

bool CDROM_Interface_Image::GetAudioTracks(int &stTrack, int &end, TMSF &leadOut) {
	stTrack = 1;
	end = (int)(tracks.size() - 1);
	FRAMES_TO_MSF(tracks[tracks.size() - 1].start + 150, &leadOut.min, &leadOut.sec, &leadOut.fr);
	return true;
}

int CDROM_Interface_Image::GetLeadoutSector() {
	return tracks.empty() ? 0 : tracks[tracks.size() - 1].start;
}

int CDROM_Interface_Image::GetSessions() {
	return tracks.empty() ? 0 : tracks.back().session;
}

int CDROM_Interface_Image::GetTrackSession(int track) {
	return (track < 1 || track > (int)tracks.size()) ? 0 : tracks[track - 1].session;
}

int CDROM_Interface_Image::GetTrackStart(int track) {
	return (track < 1 || track > (int)tracks.size()) ? 0 : tracks[track - 1].start;
}

int CDROM_Interface_Image::GetTrackEnd(int track) {
	return (track < 1 || track > (int)tracks.size()) ? 0 : tracks[track - 1].start + tracks[track - 1].length;
}

int CDROM_Interface_Image::GetSessionLeadout(int session) {
	int leadout = 0;
	for (size_t i = 0; i + 1 < tracks.size(); i++)
		if (tracks[i].session == session)
			leadout = tracks[i].start + tracks[i].length;
	return leadout;
}

void CDROM_Interface_Image::SetLeadout(int sector) {
	if (tracks.size() < 2 || sector <= tracks[tracks.size() - 2].start || sector >= tracks.back().start)
		return;
	tracks[tracks.size() - 2].length = sector - tracks[tracks.size() - 2].start;
	tracks.back().start = sector;
}

bool CDROM_Interface_Image::GetAudioTrackInfo(int track, int &track_number, TMSF &start, unsigned char &attr) {
	if (track < 1 || track > (int)tracks.size())
		return false;
	FRAMES_TO_MSF(tracks[track - 1].start + 150, &start.min, &start.sec, &start.fr);
	track_number = tracks[track - 1].track_number;
	attr = tracks[track - 1].attr;
	return true;
}

bool CDROM_Interface_Image::GetAudioSub(int sector, unsigned char &attr, unsigned char &track, unsigned char &index, TMSF &relPos, TMSF &absPos) {
	int cur_track = GetTrack(sector);
	if (cur_track < 1)
		return false;
	track = (unsigned char)cur_track;
	attr = tracks[track - 1].attr;
	index = 1;
	FRAMES_TO_MSF(sector + 150, &absPos.min, &absPos.sec, &absPos.fr);
	FRAMES_TO_MSF(sector - tracks[track - 1].start + 150, &relPos.min, &relPos.sec, &relPos.fr);
	return true;
}

bool CDROM_Interface_Image::GetMediaTrayStatus(bool &mediaPresent, bool &mediaChanged, bool &trayOpen) {
	mediaPresent = true;
	mediaChanged = false;
	trayOpen = false;
	return true;
}

bool CDROM_Interface_Image::ReadSectors(PhysPt buffer, bool raw, unsigned long sector, unsigned long num) {
	int sectorSize = raw ? RAW_SECTOR_SIZE : COOKED_SECTOR_SIZE;
	Bitu buflen = num * sectorSize;
	Bit8u *buf = new Bit8u[buflen];

	bool success = true; //Gobliiins reads 0 sectors
	for (unsigned long i = 0; i < num; i++) {
		success = ReadSector(&buf[i * sectorSize], raw, sector + i);
		if (!success)
			break;
	}

	memcpy((void *)buffer, buf, buflen);
	delete[] buf;

	return success;
}

bool CDROM_Interface_Image::LoadUnloadMedia(bool unload) {
	return true;
}

int CDROM_Interface_Image::GetTrack(int sector) {
	vector<Track>::iterator i = tracks.begin();
	vector<Track>::iterator end = tracks.end() - 1;

	while (i != end) {
		Track &curr = *i;
		Track &next = *(i + 1);
		if (curr.start <= sector && sector < next.start)
			return curr.number;
		i++;
	}
	return -1;
}

bool CDROM_Interface_Image::ReadSector(Bit8u *buffer, bool raw, unsigned long sector) {
	int track = GetTrack(sector) - 1;
	if (track < 0)
		return false;

	// between the end of the track and the start of the next one
	if (sector >= (unsigned long)(tracks[track].start + tracks[track].length)) {
		Track &next = tracks[track + 1];
		int before = next.start - (int)sector;
		if (before > next.indexed) {
			if (before > next.indexed + next.silent)
				return false; // lead-out and lead-in between sessions
			memset(buffer, 0, raw ? RAW_SECTOR_SIZE : COOKED_SECTOR_SIZE);
			return true;
		}
		track++;
	}

	int64_t seek = tracks[track].skip + ((int64_t)sector - tracks[track].start) * tracks[track].sectorSize;
	int length = (raw ? RAW_SECTOR_SIZE : COOKED_SECTOR_SIZE);
	if (tracks[track].sectorSize != RAW_SECTOR_SIZE && raw)
		return false;
	if (tracks[track].sectorSize == RAW_SECTOR_SIZE && !tracks[track].mode2 && !raw)
		seek += 16;
	if (tracks[track].mode2 && !raw)
		seek += 24;

	return tracks[track].file->read(buffer, seek, length);
}

bool CDROM_Interface_Image::LoadIsoFile(char *filename) {
	tracks.clear();

	// data track
	Track track = {0, 0, 0, 0, 0, 0, 0, false, NULL, 1, 0, 0, 0};
	bool error;
	track.file = new BinaryFile(filename, error);
	if (error) {
		delete track.file;
		return false;
	}
	track.number = 1;
	track.track_number = 1;
	track.attr = DATA_TRACK;//data

	// try to detect iso type
	if (CanReadPVD(track.file, COOKED_SECTOR_SIZE, false)) {
		track.sectorSize = COOKED_SECTOR_SIZE;
		track.mode2 = false;
	} else if (CanReadPVD(track.file, RAW_SECTOR_SIZE, false)) {
		track.sectorSize = RAW_SECTOR_SIZE;
		track.mode2 = false;
	} else if (CanReadPVD(track.file, 2336, true)) {
		track.sectorSize = 2336;
		track.mode2 = true;
	} else if (CanReadPVD(track.file, RAW_SECTOR_SIZE, true)) {
		track.sectorSize = RAW_SECTOR_SIZE;
		track.mode2 = true;
	} else {
		delete track.file;
		return false;
	}

	track.length = (int)(track.file->getLength() / track.sectorSize);
	tracks.push_back(track);

	// leadout track
	track.number = 2;
	track.track_number = 0xAA;
	track.attr = 0;
	track.start = track.length;
	track.length = 0;
	track.file = NULL;
	tracks.push_back(track);

	return true;
}

bool CDROM_Interface_Image::CanReadPVD(TrackFile *file, int sectorSize, bool mode2) {
	Bit8u pvd[COOKED_SECTOR_SIZE];
	int seek = 16 * sectorSize;        // first vd is located at sector 16
	if (sectorSize == RAW_SECTOR_SIZE && !mode2)
		seek += 16;
	if (mode2)
		seek += 24;
	file->read(pvd, seek, COOKED_SECTOR_SIZE);
	// pvd[0] = descriptor type, pvd[1..5] = standard identifier, pvd[6] = iso version (+8 for High Sierra)
	return ((pvd[0] == 1 && !strncmp((char *)(&pvd[1]), "CD001", 5) && pvd[6] == 1) ||
		(pvd[8] == 1 && !strncmp((char *)(&pvd[9]), "CDROM", 5) && pvd[14] == 1));
}

#if defined(WIN32)
static string dirname(char *file) {
	char *sep = strrchr(file, '\\');
	if (sep == NULL)
		sep = strrchr(file, '/');
	if (sep == NULL)
		return "";
	else {
		int len = (int)(sep - file);
		char tmp[MAX_FILENAME_LENGTH];
		safe_strncpy(tmp, file, len + 1);
		return tmp;
	}
}
#endif

bool CDROM_Interface_Image::LoadCueSheet(char *cuefile) {
	Track track = {0, 0, 0, 0, 0, 0, 0, false, NULL, 1, 0, 0, 0};
	tracks.clear();
	int shift = 0;
	int currPregap = 0;
	int totalPregap = 0;
	int prestart = -1; // no INDEX 00
	int session = 1;
	SessionGap gap = {-1, -1, -1, -1};
	SessionGap nextGap = gap;
	bool success;
	bool canAddTrack = false;
	char tmp[MAX_FILENAME_LENGTH];        // dirname can change its argument
	safe_strncpy(tmp, cuefile, MAX_FILENAME_LENGTH);
	string pathname(dirname(tmp));
	ifstream in;
	in.open(cuefile, ios::in);
	if (in.fail())
		return false;

	while (!in.eof()) {
		// get next line
		char buf[MAX_LINE_LENGTH];
		in.getline(buf, MAX_LINE_LENGTH);
		if (in.fail() && !in.eof())
			return false;  // probably a binary file
		istringstream line(buf);

		string command;
		GetCueKeyword(command, line);

		if (command == "TRACK") {
			if (canAddTrack)
				success = AddTrack(track, shift, prestart, totalPregap, currPregap, gap);
			else
				success = true;

			track.start = 0;
			track.skip = 0;
			track.session = session;
			currPregap = 0;
			prestart = -1;
			// the lines before TRACK speak of this track, those after it but for LBA, of the next one
			gap = nextGap;
			nextGap = SessionGap{-1, -1, -1, -1};

			line >> track.number;
			track.track_number = track.number;
			string type;
			GetCueKeyword(type, line);

			if (type == "AUDIO") {
				track.sectorSize = RAW_SECTOR_SIZE;
				track.attr = AUDIO_TRACK;
				track.mode2 = false;
			} else if (type == "MODE1/2048") {
				track.sectorSize = COOKED_SECTOR_SIZE;
				track.attr = DATA_TRACK;
				track.mode2 = false;
			} else if (type == "MODE1/2352") {
				track.sectorSize = RAW_SECTOR_SIZE;
				track.attr = DATA_TRACK;
				track.mode2 = false;
			} else if (type == "MODE2/2336") {
				track.sectorSize = 2336;
				track.attr = DATA_TRACK;
				track.mode2 = true;
			} else if (type == "MODE2/2352") {
				track.sectorSize = RAW_SECTOR_SIZE;
				track.attr = DATA_TRACK;
				track.mode2 = true;
			} else
				success = false;

			canAddTrack = true;
		} else if (command == "INDEX") {
			int index;
			line >> index;
			int frame;
			success = GetCueFrame(frame, line);

			if (index == 1)
				track.start = frame;
			else if (index == 0)
				prestart = frame;
			// ignore other indices
		} else if (command == "FILE") {
			if (canAddTrack)
				success = AddTrack(track, shift, prestart, totalPregap, currPregap, gap);
			else
				success = true;
			canAddTrack = false;

			string filename;
			GetCueString(filename, line);
			GetRealFileName(filename, pathname);
			string type;
			GetCueKeyword(type, line);

			track.file = NULL;
			bool error = true;
			if (type == "BINARY") {
				track.file = new BinaryFile(filename.c_str(), error);
			}
			if (error) {
				delete track.file;
				success = false;
			}
		} else if (command == "PREGAP")
			success = GetCueFrame(currPregap, line);
		else if (command == "CATALOG")
			success = GetCueString(mcn, line);
		else if (command == "REM") {
			GetCueRemark(line, session, nextGap);
			if (nextGap.lba >= 0) {
				if (canAddTrack)
					gap.lba = nextGap.lba;
				nextGap.lba = -1;
			}
			success = true;
		}
			// ignored commands
		else if (command == "CDTEXTFILE" || command == "FLAGS" || command == "ISRC"
			|| command == "PERFORMER" || command == "POSTGAP"
			|| command == "SONGWRITER" || command == "TITLE" || command == "")
			success = true;
			// failure
		else
			success = false;

		if (!success)
			return false;
	}
	// add last track
	if (!AddTrack(track, shift, prestart, totalPregap, currPregap, gap))
		return false;

	// add leadout track
	track.number++;
	track.track_number = 0xAA;
	track.attr = 0;//sync with load iso
	track.start = 0;
	track.length = 0;
	track.file = NULL;
	if (!AddTrack(track, shift, -1, totalPregap, 0, gap))
		return false;

	return true;
}

/* The remarks that describe the sessions of a disc. Two ways of writing them are known: redumper's, where LEAD-OUT,
   LEAD-IN and PREGAP are lengths of what lies between two sessions,
	REM LEAD-OUT 01:30:00
	REM SESSION 02
	REM LEAD-IN 01:00:00
	REM PREGAP 00:02:00
   and IsoBuster's, where LEAD-OUT is a position in the file and the start of each track comes after its INDEX 01,
	REM LEAD-OUT 33:48:70
	REM SESSION 02
	  TRACK 18 MODE2/2352
	    INDEX 01 36:20:70
	    REM LBA: 163570
   (or REM MSF: 36:22:70 = LBA: 163570). Any other remark is just that. */
void CDROM_Interface_Image::GetCueRemark(istream &in, int &session, SessionGap &gap) {
	string word;
	int value;

	GetCueKeyword(word, in);
	if (word == "SESSION") {
		if (in >> value && value > 0)
			session = value;
	} else if (word == "LEAD-OUT" || word == "LEAD-IN" || word == "PREGAP") {
		if (GetCueFrame(value, in) && value >= 0)
			(word == "LEAD-OUT" ? gap.leadout : word == "LEAD-IN" ? gap.leadin : gap.pregap) = value;
	} else if (word == "LBA:" || word == "MSF:") {
		string rest;
		getline(in, rest);
		size_t lba = rest.find("LBA:");
		const char *number = word == "LBA:" ? rest.c_str() : lba == string::npos ? "" : rest.c_str() + lba + 4;
		if (sscanf(number, "%d", &value) == 1 && value >= 0)
			gap.lba = value;
	}
}

/* Sectors between the lead-out of a session and the first track of the next one, when the sheet does not say. */
#define FIRST_LEADOUT 6750
#define NEXT_LEADOUT 2250
#define LEADIN 4500
#define SESSION_PREGAP 150

bool CDROM_Interface_Image::AddTrack(Track &curr, int &shift, int prestart, int &totalPregap, int currPregap, SessionGap &gap) {
	// frames between index 0(prestart) and 1(curr.start) must be skipped
	int skip;
	if (prestart >= 0) {
		if (prestart > curr.start)
			return false;
		skip = curr.start - prestart;
	} else
		skip = 0;

	int index = curr.start;
	int newSession = curr.session; // as the sheet numbers them; in the list they are 1, 2, 3...
	curr.session_gap = 0;
	curr.silent = currPregap;
	curr.indexed = skip;

	// first track (track number must be 1)
	if (tracks.empty()) {
		if (curr.number != 1)
			return false;
		curr.skip = (int64_t)skip * curr.sectorSize;
		curr.start += currPregap;
		totalPregap = currPregap;
		tracks.push_back(curr);
		tracks.back().session = 1;
		sheetSession = newSession;
		return true;
	}

	Track &prev = *(tracks.end() - 1);
	bool starts_session = curr.track_number != 0xAA && newSession != sheetSession;

	curr.session = prev.session + (starts_session ? 1 : 0);
	if (starts_session && gap.lba < 0) {
		int pregap = gap.pregap >= 0 ? gap.pregap : max(0, SESSION_PREGAP - skip - currPregap);
		curr.session_gap = (gap.leadout >= 0 ? gap.leadout : prev.session == 1 ? FIRST_LEADOUT : NEXT_LEADOUT) +
			(gap.leadin >= 0 ? gap.leadin : LEADIN);
		curr.silent += pregap;
		currPregap += curr.session_gap + pregap;
	}
	sheetSession = newSession;

	// current track consumes data from the same file as the previous
	if (prev.file == curr.file) {
		curr.start += shift;
		prev.length = curr.start + totalPregap - prev.start - skip;
		curr.skip += prev.skip + (int64_t)prev.length * prev.sectorSize + (int64_t)skip * curr.sectorSize;
		totalPregap += currPregap;
		curr.start += totalPregap;
		// current track uses a different file as the previous track
	} else {
		int64_t tmp = prev.file->getLength() - prev.skip;
		prev.length = (int)(tmp / prev.sectorSize);
		if (tmp % prev.sectorSize != 0)
			prev.length++; // padding

		curr.start += prev.start + prev.length + currPregap;
		curr.skip = (int64_t)skip * curr.sectorSize;
		shift += prev.start + prev.length;
		totalPregap = currPregap;
	}

	if (starts_session && gap.lba >= 0) {
		// the sheet says where the track is, and where the last session ended if the file holds what is between them
		if (gap.lba > curr.start) {
			curr.session_gap = gap.lba - curr.start;
			curr.start += curr.session_gap;
			totalPregap += curr.session_gap;
		}
		int between = index - skip - gap.leadout;
		if (gap.leadout >= 0 && prev.file == curr.file && between > 0 && between < prev.length)
			prev.length -= between;
	}

	// error checks
	if (curr.number <= 1)
		return false;
	if (prev.number + 1 != curr.number)
		return false;
	if (curr.start < prev.start + prev.length)
		return false;
	if (curr.length < 0)
		return false;

	tracks.push_back(curr);
	return true;
}

bool CDROM_Interface_Image::HasDataTrack(void) {
	//Data track has attribute 0x14
	for (track_it it = tracks.begin(); it != tracks.end(); it++) {
		if ((*it).attr == DATA_TRACK)
			return true;
	}
	return false;
}

bool CDROM_Interface_Image::HasAudioTracks(void) {
	for (track_it it = tracks.begin(); it != tracks.end(); it++) {
		if ((*it).attr == AUDIO_TRACK)
			return true;
	}
	return false;
}

bool CDROM_Interface_Image::GetRealFileName(string &filename, string &pathname) {
	// check if file exists
	struct stat test;
	if (stat(filename.c_str(), &test) == 0)
		return true;

	// check if file with path relative to cue file exists
	string tmpstr(pathname + "/" + filename);
	if (stat(tmpstr.c_str(), &test) == 0) {
		filename = tmpstr;
		return true;
	}
#if defined (WIN32) || defined(OS2)
	//Nothing
#else
	//Consider the possibility that the filename has a windows directory seperator (inside the CUE file)
	//which is common for some commercial rereleases of DOS games using DOSBox

	string copy = filename;
	size_t l = copy.size();
	for (size_t i = 0; i < l;i++) {
		if(copy[i] == '\\') copy[i] = '/';
	}

	if (stat(copy.c_str(), &test) == 0) {
		filename = copy;
		return true;
	}

	tmpstr = pathname + "/" + copy;
	if (stat(tmpstr.c_str(), &test) == 0) {
		filename = tmpstr;
		return true;
	}

#endif
	return false;
}

bool CDROM_Interface_Image::GetCueKeyword(string &keyword, istream &in) {
	in >> keyword;
	for (Bitu i = 0; i < keyword.size(); i++)
		keyword[i] = toupper(keyword[i]);

	return true;
}

bool CDROM_Interface_Image::GetCueFrame(int &frames, istream &in) {
	string msf;
	in >> msf;
	int min, sec, fr;
	bool success = sscanf(msf.c_str(), "%d:%d:%d", &min, &sec, &fr) == 3;
	frames = MSF_TO_FRAMES(min, sec, fr);

	return success;
}

bool CDROM_Interface_Image::GetCueString(string &str, istream &in) {
	int pos = (int)in.tellg();
	in >> str;
	if (str[0] == '\"') {
		if (str[str.size() - 1] == '\"') {
			str.assign(str, 1, str.size() - 2);
		} else {
			in.seekg(pos, ios::beg);
			char buffer[MAX_FILENAME_LENGTH];
			in.getline(buffer, MAX_FILENAME_LENGTH, '\"');        // skip
			in.getline(buffer, MAX_FILENAME_LENGTH, '\"');
			str = buffer;
		}
	}
	return true;
}

void CDROM_Interface_Image::ClearTracks() {
	vector<Track>::iterator i = tracks.begin();
	vector<Track>::iterator end = tracks.end();

	TrackFile *last = NULL;
	while (i != end) {
		Track &curr = *i;
		if (curr.file != last) {
			delete curr.file;
			last = curr.file;
		}
		i++;
	}
	tracks.clear();
}
