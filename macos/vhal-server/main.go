// A native VHAL server for Cuttlefish on macOS.
//
// Replaces the containerized vhal_proxy_server. That binary cannot run here: it
// is an aarch64 Linux ELF linked against Android's musl libc, libbinder and
// libartbase. But it does not need to be ported, because the guest's only
// interface to it is gRPC carrying plain protobuf -- no binder or AIDL type
// crosses the wire. This serves the same VehicleServer service, reading the same
// property JSON.
//
// Scope is deliberately narrow: enough to boot AAOS and answer the property reads
// the framework makes during startup. The prebuilt remains the reference for
// anything subtle; see docs/NATIVE-VHAL-ASSESSMENT.md.
package main

import (
	"context"
	"errors"
	"flag"
	"fmt"
	"log"
	"net"
	"os"
	"strings"
	"syscall"
	"time"

	"google.golang.org/grpc"
	"google.golang.org/protobuf/types/known/emptypb"

	pb "github.com/cuttlefish-macos/vhal-server/gen/vehicle"
)

// INITIAL_USER_INFO response codes, from InitialUserInfoResponseAction.aidl.
const (
	initialUserDefault = 0 // let Android pick; no user switch requested
	initialUserSwitch  = 1
	initialUserCreate  = 2
)

// SwitchUserMessageType / status, from SwitchUserMessageType.aidl and
// SwitchUserStatus.aidl.
const (
	switchUserVehicleResponse = 3
	switchUserStatusSuccess   = 1
)

type server struct {
	pb.UnimplementedVehicleServerServer
	st *store
}

func (s *server) GetAllPropertyConfig(_ *emptypb.Empty,
	stream grpc.ServerStreamingServer[pb.VehiclePropConfig]) error {
	for _, c := range s.st.allConfigs() {
		if err := stream.Send(c); err != nil {
			return err
		}
	}
	return nil
}

func (s *server) SetValues(ctx context.Context, reqs *pb.VehiclePropValueRequests) (*pb.SetValueResults, error) {
	out := &pb.SetValueResults{}
	for _, r := range reqs.GetRequests() {
		v := r.GetValue()
		if v == nil {
			out.Results = append(out.Results, &pb.SetValueResult{
				RequestId: r.GetRequestId(),
				Status:    pb.StatusCode_STATUS_CODE_INVALID_ARG,
			})
			continue
		}

		// The user-management properties are requests, not storage: the framework
		// writes a request and waits for a matching value to come back on the
		// property stream. Storing the write and saying OK is not enough -- that
		// is precisely the case that leaves HsumBootUserInitializer blocked in
		// getBootUser until the watchdog kills system_server, roughly every 125s.
		if resp := s.userResponse(v); resp != nil {
			s.st.set(v)
			// Publish asynchronously: the framework is still inside its set() call
			// and is not reading the stream yet.
			go func() {
				time.Sleep(10 * time.Millisecond)
				s.st.publish(resp)
			}()
		} else {
			s.st.set(v)
			// The power-state handshake: a report from car service is answered with
			// a request, as AOSP's FakeVehicleHardware does. Without it the AP stays
			// in WAIT_FOR_VHAL under system_power_policy_initial_on, which keeps
			// Bluetooth, Wi-Fi and projection off.
			if req := powerStateRequest(v); req != nil {
				go func() {
					time.Sleep(10 * time.Millisecond)
					s.st.set(req)
				}()
			}
		}

		out.Results = append(out.Results, &pb.SetValueResult{
			RequestId: r.GetRequestId(),
			Status:    pb.StatusCode_STATUS_CODE_OK,
		})
	}
	return out, nil
}

// userResponse builds the reply the framework is waiting for, or nil if this
// property needs no reply.
//
// Request layout is int32Values = [requestId, requestType, ...]; the reply must
// echo requestId so the framework can match it.
func (s *server) userResponse(v *pb.VehiclePropValue) *pb.VehiclePropValue {
	id, ok := propIDs["INITIAL_USER_INFO"]
	if ok && v.GetProp() == id {
		reqID := int32(0)
		if len(v.GetInt32Values()) > 0 {
			reqID = v.GetInt32Values()[0]
		}
		// [requestId, action, userToSwitchOrCreate.userId, flags]
		//
		// action=DEFAULT tells Android to apply its own default user selection
		// rather than switching. That is what unblocks the boot: the framework
		// needs *an* answer, not a particular one.
		return &pb.VehiclePropValue{
			Prop:        id,
			AreaId:      0,
			Timestamp:   time.Now().UnixNano(),
			Status:      pb.VehiclePropertyStatus_VEHICLE_PROPERTY_STATUS_AVAILABLE,
			Int32Values: []int32{reqID, initialUserDefault, 0, 0},
		}
	}

	if id, ok := propIDs["SWITCH_USER"]; ok && v.GetProp() == id {
		reqID := int32(0)
		if len(v.GetInt32Values()) > 0 {
			reqID = v.GetInt32Values()[0]
		}
		// [requestId, messageType, status]
		return &pb.VehiclePropValue{
			Prop:        id,
			AreaId:      0,
			Timestamp:   time.Now().UnixNano(),
			Status:      pb.VehiclePropertyStatus_VEHICLE_PROPERTY_STATUS_AVAILABLE,
			Int32Values: []int32{reqID, switchUserVehicleResponse, switchUserStatusSuccess},
		}
	}

	// CREATE_USER / REMOVE_USER / USER_IDENTIFICATION_ASSOCIATION are not part of
	// the boot path; a plain OK is returned and no response is published. If a
	// caller ever waits on one, it will time out visibly rather than silently
	// getting a wrong answer.
	return nil
}

func (s *server) UpdateSampleRate(_ context.Context, _ *pb.UpdateSampleRateRequest) (*pb.VehicleHalCallStatus, error) {
	// Accepted and ignored: nothing here generates continuous values, so there is
	// no rate to change. Reporting OK is honest for a static store; reporting an
	// error would make CarService log a failure for a request that had no effect
	// either way.
	return &pb.VehicleHalCallStatus{StatusCode: pb.StatusCode_STATUS_CODE_OK}, nil
}

func (s *server) CheckHealth(_ context.Context, _ *emptypb.Empty) (*pb.VehicleHalCallStatus, error) {
	return &pb.VehicleHalCallStatus{StatusCode: pb.StatusCode_STATUS_CODE_OK}, nil
}

func (s *server) Dump(_ context.Context, _ *pb.DumpOptions) (*pb.DumpResult, error) {
	s.st.mu.RLock()
	n := len(s.st.values)
	s.st.mu.RUnlock()
	return &pb.DumpResult{
		CallerShouldDumpState: false,
		Buffer:                fmt.Sprintf("native macOS VHAL server\n%d property values held\n", n),
	}, nil
}

func (s *server) StartPropertyValuesStream(_ *emptypb.Empty,
	stream grpc.ServerStreamingServer[pb.VehiclePropValues]) error {
	ch := s.st.subscribe()
	defer s.st.unsubscribe(ch)
	for {
		select {
		case msg, ok := <-ch:
			if !ok {
				return nil
			}
			if err := stream.Send(msg); err != nil {
				return err
			}
		case <-stream.Context().Done():
			return nil
		}
	}
}

func (s *server) Subscribe(_ context.Context, _ *pb.SubscribeRequest) (*pb.VehicleHalCallStatus, error) {
	// Every property is already published on change through the single values
	// stream, so per-property subscription needs no extra bookkeeping here.
	return &pb.VehicleHalCallStatus{StatusCode: pb.StatusCode_STATUS_CODE_OK}, nil
}

func (s *server) Unsubscribe(_ context.Context, _ *pb.UnsubscribeRequest) (*pb.VehicleHalCallStatus, error) {
	return &pb.VehicleHalCallStatus{StatusCode: pb.StatusCode_STATUS_CODE_OK}, nil
}

// parseArgs accepts two calling conventions:
//
//	vhal-server --config_dir=DIR [--addr=HOST:PORT]
//	vhal_proxy_server DIR ADDR [ADDR...]      (how run_cvd invokes the prebuilt)
//
// where ADDR is HOST:PORT or unix://PATH. The second form lets run_cvd launch
// this binary, installed as vhal_proxy_server, with no changes: with
// vhost-user vsock it passes the unix socket that vhost-device-vsock forwards
// guest connections for vsock port 9300 to.
func parseArgs() (configDir string, addrs []string) {
	cfg := flag.String("config_dir", "",
		"directory of VHAL property JSON (the prebuilt's vhalconfig)")
	addr := flag.String("addr", "", "address to serve gRPC on (default 127.0.0.1:9300)")
	flag.Parse()
	configDir = *cfg
	rest := flag.Args()
	if configDir == "" && len(rest) > 0 {
		configDir, rest = rest[0], rest[1:]
	}
	addrs = rest
	if *addr != "" {
		addrs = append(addrs, *addr)
	}
	if len(addrs) == 0 {
		addrs = []string{"127.0.0.1:9300"}
	}
	return
}

func listen(addr string) (net.Listener, error) {
	if path, ok := strings.CutPrefix(addr, "unix://"); ok {
		// A stale socket from a previous run would make Listen fail.
		_ = os.Remove(path)
		l, err := net.Listen("unix", path)
		if err != nil {
			return nil, err
		}
		_ = os.Chmod(path, 0o666)
		return l, nil
	}
	if strings.HasPrefix(addr, "vsock:") {
		return nil, fmt.Errorf("%s: AF_VSOCK is not available on macOS; run_cvd "+
			"passes unix://... when vhost_user_vsock is on", addr)
	}
	return net.Listen("tcp", addr)
}

func main() {
	configDir, addrs := parseArgs()
	if configDir == "" {
		fmt.Fprintln(os.Stderr, "usage: vhal-server --config_dir=DIR [--addr=ADDR] | vhal-server DIR ADDR...")
		os.Exit(2)
	}

	st := newStore()
	if err := st.load(configDir); err != nil {
		log.Fatalf("loading config: %v", err)
	}

	grpcServer := grpc.NewServer()
	pb.RegisterVehicleServerServer(grpcServer, &server{st: st})

	errc := make(chan error, len(addrs))
	served := 0
	for _, a := range addrs {
		lis, err := listen(a)
		if err != nil {
			// run_cvd always asks for the tap network's host address
			// (192.168.98.1). Without taps (slirp) no interface owns it, and the
			// guest reaches us over vsock anyway, so skip rather than die.
			if errors.Is(err, syscall.EADDRNOTAVAIL) {
				log.Printf("skipping %s: %v", a, err)
				continue
			}
			log.Fatalf("listen %s: %v", a, err)
		}
		log.Printf("VHAL serving on %s", a)
		served++
		go func() { errc <- grpcServer.Serve(lis) }()
	}
	if served == 0 {
		log.Fatalf("no usable listen address in %v", addrs)
	}
	log.Fatalf("serve: %v", <-errc)
}

// GetValues answers reads. A property absent from the store is reported as
// NOT_AVAILABLE per request rather than failing the whole call: the framework
// batches unrelated properties, and failing the batch would hide the ones that
// are fine.
func (s *server) GetValues(_ context.Context, reqs *pb.VehiclePropValueRequests) (*pb.GetValueResults, error) {
	out := &pb.GetValueResults{}
	for _, r := range reqs.GetRequests() {
		want := r.GetValue()
		if want == nil {
			out.Results = append(out.Results, &pb.GetValueResult{
				RequestId: r.GetRequestId(),
				Status:    pb.StatusCode_STATUS_CODE_INVALID_ARG,
			})
			continue
		}
		v := s.st.get(want.GetProp(), want.GetAreaId())
		if v == nil {
			out.Results = append(out.Results, &pb.GetValueResult{
				RequestId: r.GetRequestId(),
				Status:    pb.StatusCode_STATUS_CODE_NOT_AVAILABLE,
			})
			continue
		}
		out.Results = append(out.Results, &pb.GetValueResult{
			RequestId: r.GetRequestId(),
			Status:    pb.StatusCode_STATUS_CODE_OK,
			Value:     v,
		})
	}
	return out, nil
}

// --- RPCs newer than AOSP main's published proto -------------------------------
//
// These three query *metadata about* properties rather than property state:
// what the legal range or enumerated set for a (property, area) pair is. The
// prebuilt derives them from the config's minInt32Value/maxFloatValue/
// supportedEnumValues fields.
//
// The guest calls all three on this image, so they cannot be left unimplemented
// -- an UNIMPLEMENTED status is a hard error to the client, not a soft "no data".

// GetMinMaxSupportedValues answers with the range recorded in the config, and
// NOT_AVAILABLE for a (property, area) that declares none. That distinction
// matters: reporting OK with a zero range would tell the framework the property is
// pinned to zero, whereas NOT_AVAILABLE correctly says "unconstrained here".
func (s *server) GetMinMaxSupportedValues(_ context.Context,
	req *pb.GetMinMaxSupportedValuesRequest) (*pb.GetMinMaxSupportedValuesResult, error) {
	out := &pb.GetMinMaxSupportedValuesResult{}
	for _, pa := range req.GetPropIdAreaId() {
		r := s.st.minMax(pa.GetPropId(), pa.GetAreaId())
		out.Result = append(out.Result, r)
	}
	return out, nil
}

// GetSupportedValuesLists answers with the enumerated values recorded in the
// config. An empty list is returned as OK with no entries rather than
// NOT_AVAILABLE, because "this property has no enumerated restriction" is a
// meaningful answer and is what the config expresses by omitting the field.
func (s *server) GetSupportedValuesLists(_ context.Context,
	req *pb.GetSupportedValuesListsRequest) (*pb.GetSupportedValuesListsResult, error) {
	out := &pb.GetSupportedValuesListsResult{}
	for _, pa := range req.GetPropIdAreaId() {
		out.Result = append(out.Result, s.st.supportedValues(pa.GetPropId(), pa.GetAreaId()))
	}
	return out, nil
}

// StartSupportedValuesChangeStream holds the stream open and sends nothing.
//
// Supported-value *changes* happen when a property's legal range shifts at
// runtime -- a seat that can no longer move to a position, say. Nothing here
// mutates ranges, since they come from static config, so there is genuinely
// nothing to report. Closing the stream instead would make the client treat it as
// a failure and retry; holding it open is the honest representation of "subscribed,
// no changes".
func (s *server) StartSupportedValuesChangeStream(_ *emptypb.Empty,
	stream grpc.ServerStreamingServer[pb.SupportedValuesChange]) error {
	<-stream.Context().Done()
	return nil
}

// VehicleApPowerStateReport and VehicleApPowerStateReq values (AOSP
// hardware/interfaces/automotive/vehicle/aidl_property).
const (
	apReportWaitForVhal      = 1
	apReportDeepSleepEntry   = 2
	apReportDeepSleepExit    = 3
	apReportShutdownStart    = 5
	apReportShutdownCanceled = 8
	apReportHibernationEntry = 9
	apReportHibernationExit  = 10

	apReqOn       = 0
	apReqFinished = 3
)

// powerStateRequest is FakeVehicleHardware's answer to an AP_POWER_STATE_REPORT:
// the AP that waits for the vehicle, or comes back from sleep, is told ON; one
// that is entering sleep or shutting down is told FINISHED. Anything else, and
// every other property, has no answer.
func powerStateRequest(v *pb.VehiclePropValue) *pb.VehiclePropValue {
	if v.GetProp() != propIDs["AP_POWER_STATE_REPORT"] || len(v.GetInt32Values()) == 0 {
		return nil
	}
	var state int32
	switch v.GetInt32Values()[0] {
	case apReportWaitForVhal, apReportDeepSleepExit, apReportShutdownCanceled, apReportHibernationExit:
		state = apReqOn
	case apReportDeepSleepEntry, apReportShutdownStart, apReportHibernationEntry:
		state = apReqFinished
	default:
		return nil
	}
	return &pb.VehiclePropValue{
		Prop:        propIDs["AP_POWER_STATE_REQ"],
		AreaId:      0,
		Int32Values: []int32{state, 0},
	}
}
