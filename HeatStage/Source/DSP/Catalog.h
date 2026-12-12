#pragma once
// GENERADO por gen_presets.py - no editar a mano
namespace sat {
	namespace catalog {
		struct TypeInfo { const char* name; const char* subtitle; int firstVoicing; int numVoicings; bool hasSpeed; };
		struct VoicingInfo { const char* name; int type; int firstPreset; int numSpeeds; };
		static const TypeInfo types[] = {
		  { "A", "Triode", 0, 2, false },
		  { "B", "Pentode", 2, 2, false },
		  { "C", "Tube Alt", 4, 2, false },
		  { "D", "Op-Amp", 6, 2, false },
		  { "E", "FET", 8, 1, false },
		  { "F", "Tape", 9, 3, false },
		  { "G", "Console", 12, 2, false },
		};
		static const int numTypes = 7;
		static const VoicingInfo voicings[] = {
		  { "1", 0, 0, 1 },   // fuente: black-T
		  { "2", 0, 1, 1 },   // fuente: deca-T
		  { "1", 1, 2, 1 },   // fuente: black-P
		  { "2", 1, 17, 1 },  // Type B Modo 2
		  { "1", 2, 3, 1 },   // fuente: ao2-5
		  { "2", 2, 4, 1 },   // fuente: ao2-6
		  { "1", 3, 5, 1 },   // fuente: laQ-main_s
		  { "2", 3, 6, 1 },   // fuente: laQ-main_h
		  { "1", 4, 7, 1 },   // fuente: ao1-main
		  { "1", 5, 8, 1 },   // fuente: deca-A
		  { "2", 5, 9, 1 },   // fuente: a8-tape250
		  { "3", 5, 12, 1 },   // fuente: a8-tape456
		  { "1", 6, 15, 1 },   // fuente: deca-N
		  { "2", 6, 16, 1 },   // fuente: deca-E
		};
		static const int numVoicings = 14;
		static const char* speedNames[] = { "7.5", "15", "30" };
	}
}