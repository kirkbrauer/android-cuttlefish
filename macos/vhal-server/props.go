// Property identifiers and the encoding of the ones that carry structure.
//
// VehicleProperty ids are a bitfield: the low 16 bits are an ordinal, and the
// upper bits encode the value type, area type and group. The config JSON refers
// to properties symbolically ("VehicleProperty::INFO_FUEL_CAPACITY"), so a name
// to id mapping is needed for every property the guest may ask about.
//
// Only the ids are listed here rather than a generated enum: VehicleProperty.aidl
// has several hundred entries, most of which this server never needs to name, and
// a hand-maintained subset that is wrong is worse than one that is visibly
// partial. Anything absent is still served -- see resolveProp.

package main

import (
	"strconv"
	"strings"
)

// Type, area and group bits from VehiclePropertyType.aidl /
// VehiclePropertyGroup.aidl / VehicleArea.aidl.
const (
	typeString  = 0x00100000
	typeBoolean = 0x00200000
	typeInt32   = 0x00400000
	typeInt32Ve = 0x00410000
	typeInt64   = 0x00500000
	typeInt64Ve = 0x00510000
	typeFloat   = 0x00600000
	typeFloatVe = 0x00610000
	typeBytes   = 0x00700000
	typeMixed   = 0x00e00000

	groupSystem = 0x10000000
	groupVendor = 0x20000000

	areaGlobal = 0x01000000
	areaWindow = 0x03000000
	areaSeat   = 0x05000000
	areaDoor   = 0x06000000
	areaMirror = 0x04000000
	areaWheel  = 0x07000000
)

// The properties this server names explicitly. Everything here is either
// boot-critical or commonly read by automotive apps during startup.
//
// Values are from VehicleProperty.aidl. They are written as composed constants
// rather than raw hex so a mistake is visible: id = group|area|type|ordinal.
// propIDs is the generated table; see propids.go and
// tools/extract-vhal-props.py. The hand-written table that used to live here was
// wrong for two of the nine entries I spot-checked, including INITIAL_USER_INFO,
// which is the one property the boot depends on -- composing ids from the
// type/area/group bits does not hold for every property group.
var propIDs = generatedPropIDs

// resolveProp turns a config entry's "property" field into a numeric id.
//
// Three forms appear in the wild:
//
//	"VehicleProperty::GEAR_SELECTION"   symbolic, the common case
//	"0x11400400"                        raw hex, used by vendor configs
//	289408000                           raw decimal
//
// An unknown symbolic name returns ok=false and the caller skips it. That is
// deliberate: serving a property under a *guessed* id would put values on the
// wire against the wrong property, which is far worse than not serving it. The
// count of skipped properties is logged at startup so the gap is visible.
func resolveProp(s string) (int32, bool) {
	s = strings.TrimSpace(s)

	if name, ok := strings.CutPrefix(s, "VehicleProperty::"); ok {
		id, known := propIDs[name]
		return id, known
	}
	// VendorProperty::X and other namespaces are not modelled.
	if strings.Contains(s, "::") {
		return 0, false
	}
	base, digits := 10, s
	if d, ok := strings.CutPrefix(strings.ToLower(s), "0x"); ok {
		base, digits = 16, d
	}
	if v, err := strconv.ParseInt(digits, base, 64); err == nil {
		return int32(v), true
	}
	return 0, false
}

// Value type of a property, from its id. Used to decide which of the parallel
// int32/float/int64/string fields in VehiclePropValue to populate.
func propType(id int32) int32 { return id & 0x00ff0000 }
