// In-memory property store, loaded from the same JSON the prebuilt reads.

package main

import (
	"encoding/json"
	"fmt"
	"log"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"sync"
	"time"

	pb "github.com/cuttlefish-macos/vhal-server/gen/vehicle"
)

// The subset of the config schema this server uses. The files also carry
// "comment", "supportedEnumValues", "hasSupportedValueInfo" and
// "supportVariableUpdateRate", which are either documentation or belong to the
// three newer RPCs the guest here does not call.
type configFile struct {
	APIVersion int           `json:"apiVersion"`
	Properties []configEntry `json:"properties"`
}

type configEntry struct {
	Property      any          `json:"property"`
	DefaultValue  *configValue `json:"defaultValue"`
	Areas         []configArea `json:"areas"`
	ConfigArray   []any        `json:"configArray"`
	MinSampleRate *float32     `json:"minSampleRate"`
	MaxSampleRate *float32     `json:"maxSampleRate"`
	MinInt32Value *int32       `json:"minInt32Value"`
	MaxInt32Value *int32       `json:"maxInt32Value"`
	MinFloatValue *float32     `json:"minFloatValue"`
	MaxFloatValue *float32     `json:"maxFloatValue"`
	Access        any          `json:"access"`
	ChangeMode    any          `json:"changeMode"`
}

type configArea struct {
	AreaID        any          `json:"areaId"`
	DefaultValue  *configValue `json:"defaultValue"`
	MinInt32Value *int32       `json:"minInt32Value"`
	MaxInt32Value *int32       `json:"maxInt32Value"`
	MinFloatValue *float32     `json:"minFloatValue"`
	MaxFloatValue *float32     `json:"maxFloatValue"`
}

// Values in the JSON are heterogeneous: numbers, strings, or symbolic constants
// like "VehicleGear::GEAR_PARK". Symbolic values are kept as-is and resolved
// lazily, because most are never read.
type configValue struct {
	Int32Values []any `json:"int32Values"`
	Int64Values []any `json:"int64Values"`
	FloatValues []any `json:"floatValues"`
	StringValue any   `json:"stringValue"`
}

// key identifies one (property, area) pair. Global properties use area 0.
type key struct {
	prop int32
	area int32
}

type store struct {
	mu      sync.RWMutex
	values  map[key]*pb.VehiclePropValue
	configs map[int32]*pb.VehiclePropConfig
	// Areas seen per property, so a get for an unconfigured area can fall back
	// to the global value rather than erroring.
	areas map[int32][]int32

	// Subscribers to the property-values stream. The guest opens exactly one
	// (StartPropertyValuesStream), but nothing here assumes that.
	subMu sync.Mutex
	subs  map[chan *pb.VehiclePropValues]struct{}
}

func newStore() *store {
	return &store{
		values:  map[key]*pb.VehiclePropValue{},
		configs: map[int32]*pb.VehiclePropConfig{},
		areas:   map[int32][]int32{},
		subs:    map[chan *pb.VehiclePropValues]struct{}{},
	}
}

// resolveSymbol turns a symbolic config value into a number.
//
// Three forms occur:
//
//	"VehicleGear::GEAR_PARK"     an AOSP enum constant
//	"Constants::HVAC_ALL"        a config-loader constant, defined in AOSP C++
//	                             (JsonConfigLoader.cpp) rather than any enum
//	"Seat::ROW_1_LEFT|Seat::..." an OR of constants
//
// Skipping these was what left the areaConfig count at 251 against the prebuilt's
// 618, and made GEAR_SELECTION report no value where the prebuilt reports PARK:
// 344 of the config's 452 areaId entries are symbolic.
func resolveSymbol(s string) (int64, bool) {
	s = strings.TrimSpace(s)
	// OR-combination.
	if strings.Contains(s, "|") {
		var acc int64
		any := false
		for _, part := range strings.Split(s, "|") {
			if v, ok := resolveSymbol(part); ok {
				acc |= v
				any = true
			} else {
				return 0, false
			}
		}
		return acc, any
	}
	if v, ok := generatedAreas[s]; ok {
		return int64(v), true
	}
	if v, ok := generatedEnums[s]; ok {
		return v, true
	}
	// A bare number in string form.
	if v, err := strconv.ParseInt(s, 0, 64); err == nil {
		return v, true
	}
	return 0, false
}

func asInt32(v any) (int32, bool) {
	switch t := v.(type) {
	case float64:
		return int32(t), true
	case string:
		if n, ok := resolveSymbol(t); ok {
			return int32(n), true
		}
		return 0, false
	}
	return 0, false
}

func asFloat32(v any) (float32, bool) {
	if f, ok := v.(float64); ok {
		return float32(f), true
	}
	if s, ok := v.(string); ok {
		if n, ok := resolveSymbol(s); ok {
			return float32(n), true
		}
	}
	return 0, false
}

func asInt64(v any) (int64, bool) {
	if f, ok := v.(float64); ok {
		return int64(f), true
	}
	if s, ok := v.(string); ok {
		return resolveSymbol(s)
	}
	return 0, false
}

// toPropValue builds a wire value from a config entry, populating only the field
// matching the property's declared type.
func toPropValue(prop, area int32, cv *configValue) *pb.VehiclePropValue {
	v := &pb.VehiclePropValue{
		Prop:      prop,
		AreaId:    area,
		Timestamp: time.Now().UnixNano(),
		Status:    pb.VehiclePropertyStatus_VEHICLE_PROPERTY_STATUS_AVAILABLE,
	}
	if cv == nil {
		return v
	}
	for _, x := range cv.Int32Values {
		if i, ok := asInt32(x); ok {
			v.Int32Values = append(v.Int32Values, i)
		}
	}
	for _, x := range cv.Int64Values {
		if i, ok := asInt64(x); ok {
			v.Int64Values = append(v.Int64Values, i)
		}
	}
	for _, x := range cv.FloatValues {
		if f, ok := asFloat32(x); ok {
			v.FloatValues = append(v.FloatValues, f)
		}
	}
	if s, ok := cv.StringValue.(string); ok {
		v.StringValue = s
	}
	return v
}

// load reads every *.json in dir, mirroring how the prebuilt is pointed at a
// config directory rather than individual files.
func (s *store) load(dir string) error {
	files, err := filepath.Glob(filepath.Join(dir, "*.json"))
	if err != nil {
		return err
	}
	if len(files) == 0 {
		return fmt.Errorf("no *.json config in %s", dir)
	}

	var loaded, skipped int
	for _, f := range files {
		raw, err := os.ReadFile(f)
		if err != nil {
			return fmt.Errorf("%s: %w", f, err)
		}
		var cf configFile
		if err := json.Unmarshal(raw, &cf); err != nil {
			return fmt.Errorf("%s: %w", f, err)
		}
		for _, e := range cf.Properties {
			name, _ := e.Property.(string)
			if name == "" {
				// Numeric property id.
				if id, ok := asInt32(e.Property); ok {
					s.add(id, e)
					loaded++
					continue
				}
				skipped++
				continue
			}
			id, ok := resolveProp(name)
			if !ok {
				skipped++
				continue
			}
			s.add(id, e)
			loaded++
		}
	}

	log.Printf("loaded %d properties from %s (%d skipped: property id not known to this server; see props.go)",
		loaded, dir, skipped)
	return nil
}

func (s *store) add(id int32, e configEntry) {
	s.mu.Lock()
	defer s.mu.Unlock()

	cfg := &pb.VehiclePropConfig{Prop: id}
	// The JSON states access/changeMode for only a few properties; for the rest
	// the prebuilt applies AOSP's per-property defaults. Without them every
	// property reports access NONE and the guest rejects writes (ACCESS_DENIED),
	// which crashes com.android.car on its first ANDROID_EPOCH_TIME set.
	name := propNameByID(id)
	if v, ok := enumValue(e.Access, accessNames); ok {
		cfg.Access = pb.VehiclePropertyAccess(v)
	} else if v, ok := defaultAccess[name]; ok {
		cfg.Access = pb.VehiclePropertyAccess(v)
	}
	if v, ok := enumValue(e.ChangeMode, changeModeNames); ok {
		cfg.ChangeMode = pb.VehiclePropertyChangeMode(v)
	} else if v, ok := defaultChangeMode[name]; ok {
		cfg.ChangeMode = pb.VehiclePropertyChangeMode(v)
	}
	if e.MinSampleRate != nil {
		cfg.MinSampleRate = *e.MinSampleRate
	}
	if e.MaxSampleRate != nil {
		cfg.MaxSampleRate = *e.MaxSampleRate
	}
	for _, c := range e.ConfigArray {
		if i, ok := asInt32(c); ok {
			cfg.ConfigArray = append(cfg.ConfigArray, i)
		}
	}

	if len(e.Areas) == 0 {
		// Global property.
		cfg.AreaConfigs = []*pb.VehicleAreaConfig{{AreaId: 0}}
		s.values[key{id, 0}] = toPropValue(id, 0, e.DefaultValue)
		s.areas[id] = []int32{0}
	} else {
		for _, a := range e.Areas {
			area, ok := asInt32(a.AreaID)
			if !ok {
				// Symbolic area (e.g. "Seat::ROW_1_LEFT"). Skipped rather than
				// guessed; a wrong area id would attach values to the wrong seat.
				continue
			}
			ac := &pb.VehicleAreaConfig{AreaId: area}
			if a.MinInt32Value != nil {
				ac.MinInt32Value = *a.MinInt32Value
			}
			if a.MaxInt32Value != nil {
				ac.MaxInt32Value = *a.MaxInt32Value
			}
			if a.MinFloatValue != nil {
				ac.MinFloatValue = *a.MinFloatValue
			}
			if a.MaxFloatValue != nil {
				ac.MaxFloatValue = *a.MaxFloatValue
			}
			cfg.AreaConfigs = append(cfg.AreaConfigs, ac)

			dv := a.DefaultValue
			if dv == nil {
				dv = e.DefaultValue
			}
			s.values[key{id, area}] = toPropValue(id, area, dv)
			s.areas[id] = append(s.areas[id], area)
		}
	}
	s.configs[id] = cfg
}

func (s *store) allConfigs() []*pb.VehiclePropConfig {
	s.mu.RLock()
	defer s.mu.RUnlock()
	out := make([]*pb.VehiclePropConfig, 0, len(s.configs))
	for _, c := range s.configs {
		out = append(out, c)
	}
	return out
}

// get returns the stored value, falling back to the global area. Returns nil if
// the property is unknown.
func (s *store) get(prop, area int32) *pb.VehiclePropValue {
	s.mu.RLock()
	defer s.mu.RUnlock()
	if v, ok := s.values[key{prop, area}]; ok {
		return v
	}
	if v, ok := s.values[key{prop, 0}]; ok {
		return v
	}
	return nil
}

// set stores a value and notifies subscribers. Unknown properties are accepted
// and created: the guest legitimately writes properties that have no configured
// default, and rejecting those would break writes the prebuilt allows.
func (s *store) set(v *pb.VehiclePropValue) {
	c := &pb.VehiclePropValue{
		Prop:        v.Prop,
		AreaId:      v.AreaId,
		Timestamp:   time.Now().UnixNano(),
		Status:      pb.VehiclePropertyStatus_VEHICLE_PROPERTY_STATUS_AVAILABLE,
		Int32Values: append([]int32(nil), v.Int32Values...),
		Int64Values: append([]int64(nil), v.Int64Values...),
		FloatValues: append([]float32(nil), v.FloatValues...),
		ByteValues:  append([]byte(nil), v.ByteValues...),
		StringValue: v.StringValue,
	}
	s.mu.Lock()
	s.values[key{v.Prop, v.AreaId}] = c
	s.mu.Unlock()
	// VEHICLE_MAP_SERVICE is a message channel *to* a HAL-side VMS server, and
	// there is none here. Echoing car service's own START_SESSION back as if the
	// HAL had sent it makes VmsHalService throw "VmsClient is not connected"
	// (the broker is disabled), which kills com.android.car in a loop.
	if id, ok := propIDs["VEHICLE_MAP_SERVICE"]; ok && v.Prop == id {
		return
	}
	s.publish(c)
}

// publish fans a value out to every open stream. A slow or dead subscriber is
// skipped rather than blocking the write: the guest's reader is on the other side
// of vsock, and stalling SetValues on it would make the whole VHAL appear hung.
func (s *store) publish(vals ...*pb.VehiclePropValue) {
	msg := &pb.VehiclePropValues{Values: vals}
	s.subMu.Lock()
	defer s.subMu.Unlock()
	for ch := range s.subs {
		select {
		case ch <- msg:
		default:
		}
	}
}

func (s *store) subscribe() chan *pb.VehiclePropValues {
	ch := make(chan *pb.VehiclePropValues, 64)
	s.subMu.Lock()
	s.subs[ch] = struct{}{}
	s.subMu.Unlock()
	return ch
}

func (s *store) unsubscribe(ch chan *pb.VehiclePropValues) {
	s.subMu.Lock()
	delete(s.subs, ch)
	s.subMu.Unlock()
	close(ch)
}

// --- supported-value metadata --------------------------------------------------

// minMax reports the range for one (property, area), from the AreaConfig the
// config produced.
//
// The proto carries min/max as RawPropValues, so the value has to be placed in the
// field matching the property's type: an int32 property with its range reported in
// float_values would be silently ignored by the client.
func (s *store) minMax(prop, area int32) *pb.MinMaxSupportedValueResult {
	s.mu.RLock()
	cfg := s.configs[prop]
	s.mu.RUnlock()
	if cfg == nil {
		return &pb.MinMaxSupportedValueResult{Status: pb.StatusCode_STATUS_CODE_INVALID_ARG}
	}

	var ac *pb.VehicleAreaConfig
	for _, c := range cfg.GetAreaConfigs() {
		if c.GetAreaId() == area {
			ac = c
			break
		}
	}
	if ac == nil && len(cfg.GetAreaConfigs()) > 0 {
		// Fall back to the global/first area, mirroring how get() falls back.
		ac = cfg.GetAreaConfigs()[0]
	}
	if ac == nil {
		return &pb.MinMaxSupportedValueResult{Status: pb.StatusCode_STATUS_CODE_NOT_AVAILABLE}
	}

	res := &pb.MinMaxSupportedValueResult{Status: pb.StatusCode_STATUS_CODE_OK}
	switch propType(prop) {
	case typeInt32, typeInt32Ve, typeBoolean:
		if ac.GetMinInt32Value() == 0 && ac.GetMaxInt32Value() == 0 {
			return &pb.MinMaxSupportedValueResult{Status: pb.StatusCode_STATUS_CODE_NOT_AVAILABLE}
		}
		res.MinSupportedValue = &pb.RawPropValues{Int32Values: []int32{ac.GetMinInt32Value()}}
		res.MaxSupportedValue = &pb.RawPropValues{Int32Values: []int32{ac.GetMaxInt32Value()}}
	case typeInt64, typeInt64Ve:
		if ac.GetMinInt64Value() == 0 && ac.GetMaxInt64Value() == 0 {
			return &pb.MinMaxSupportedValueResult{Status: pb.StatusCode_STATUS_CODE_NOT_AVAILABLE}
		}
		res.MinSupportedValue = &pb.RawPropValues{Int64Values: []int64{ac.GetMinInt64Value()}}
		res.MaxSupportedValue = &pb.RawPropValues{Int64Values: []int64{ac.GetMaxInt64Value()}}
	case typeFloat, typeFloatVe:
		if ac.GetMinFloatValue() == 0 && ac.GetMaxFloatValue() == 0 {
			return &pb.MinMaxSupportedValueResult{Status: pb.StatusCode_STATUS_CODE_NOT_AVAILABLE}
		}
		res.MinSupportedValue = &pb.RawPropValues{FloatValues: []float32{ac.GetMinFloatValue()}}
		res.MaxSupportedValue = &pb.RawPropValues{FloatValues: []float32{ac.GetMaxFloatValue()}}
	default:
		// String, bytes and mixed properties have no numeric range.
		return &pb.MinMaxSupportedValueResult{Status: pb.StatusCode_STATUS_CODE_NOT_AVAILABLE}
	}
	return res
}

// supportedValues reports the enumerated legal values for one (property, area).
func (s *store) supportedValues(prop, area int32) *pb.SupportedValuesListResult {
	s.mu.RLock()
	cfg := s.configs[prop]
	s.mu.RUnlock()
	if cfg == nil {
		return &pb.SupportedValuesListResult{Status: pb.StatusCode_STATUS_CODE_INVALID_ARG}
	}

	var ac *pb.VehicleAreaConfig
	for _, c := range cfg.GetAreaConfigs() {
		if c.GetAreaId() == area {
			ac = c
			break
		}
	}
	if ac == nil && len(cfg.GetAreaConfigs()) > 0 {
		ac = cfg.GetAreaConfigs()[0]
	}

	res := &pb.SupportedValuesListResult{Status: pb.StatusCode_STATUS_CODE_OK}
	if ac == nil {
		return res
	}
	// supported_enum_values is int64 in the config regardless of the property's
	// own type, so each entry is emitted in the property's field.
	for _, v := range ac.GetSupportedEnumValues() {
		switch propType(prop) {
		case typeInt32, typeInt32Ve, typeBoolean:
			res.SupportedValuesList = append(res.SupportedValuesList,
				&pb.RawPropValues{Int32Values: []int32{int32(v)}})
		case typeInt64, typeInt64Ve:
			res.SupportedValuesList = append(res.SupportedValuesList,
				&pb.RawPropValues{Int64Values: []int64{v}})
		case typeFloat, typeFloatVe:
			res.SupportedValuesList = append(res.SupportedValuesList,
				&pb.RawPropValues{FloatValues: []float32{float32(v)}})
		}
	}
	return res
}


var accessNames = map[string]int32{"NONE": 0, "READ": 1, "WRITE": 2, "READ_WRITE": 3}
var changeModeNames = map[string]int32{"STATIC": 0, "ON_CHANGE": 1, "CONTINUOUS": 2}

// enumValue reads an enum from the config JSON, which spells it either as a
// number or as "VehiclePropertyAccess::READ_WRITE".
func enumValue(v any, names map[string]int32) (int32, bool) {
	switch t := v.(type) {
	case nil:
		return 0, false
	case float64:
		return int32(t), true
	case string:
		if i := strings.LastIndex(t, "::"); i >= 0 {
			t = t[i+2:]
		}
		n, ok := names[t]
		return n, ok
	}
	return 0, false
}

var namesByID map[int32]string

// propNameByID is the inverse of propIDs, keyed by the bare property name.
func propNameByID(id int32) string {
	if namesByID == nil {
		namesByID = make(map[int32]string, len(propIDs))
		for n, v := range propIDs {
			namesByID[v] = strings.TrimPrefix(n, "VehicleProperty::")
		}
	}
	return namesByID[id]
}
