//go:build windows

package main

import (
    "bytes"
    "encoding/json"
    "errors"
    "io"
    "reflect"
    "strconv"
    "unsafe"

    "golang.org/x/sys/windows"
)

// Validate tokens before decoding: encoding/json otherwise permits repeated
// members, case-insensitive field aliases, and null for scalar fields.
func decodeStrictRequest(input io.Reader) (request,error) {
    var req request
    data,err:=io.ReadAll(io.LimitReader(input,65537))
    if err!=nil{return req,err}
    if len(data)>65536{return req,errors.New("request size limit exceeded")}
    decoder:=json.NewDecoder(bytes.NewReader(data));decoder.UseNumber()
    remaining:=8192
    var value func(reflect.Type,int) error
    value=func(kind reflect.Type,depth int) error {
        remaining--;if remaining<0||depth>16{return errors.New("request complexity limit exceeded")}
        token,err:=decoder.Token();if err!=nil{return err}
        switch kind.Kind() {
        case reflect.Struct:
            if token!=json.Delim('{'){return errors.New("expected request object")}
            seen:=make(map[string]bool)
            for decoder.More() {
                remaining--;if remaining<0{return errors.New("request complexity limit exceeded")}
                keyToken,err:=decoder.Token();if err!=nil{return err}
                key,ok:=keyToken.(string);if !ok||seen[key]{return errors.New("duplicate or invalid request member")};seen[key]=true
                field,ok:=kind.FieldByName(key);if !ok||field.PkgPath!=""{return errors.New("unknown request member")}
                if err=value(field.Type,depth+1);err!=nil{return err}
            }
            end,err:=decoder.Token();if err!=nil{return err};if end!=json.Delim('}'){return errors.New("invalid request object")}
        case reflect.Slice:
            if token!=json.Delim('['){return errors.New("expected request array")}
            count:=0
            for decoder.More(){count++;if count>128{return errors.New("request array limit exceeded")};if err=value(kind.Elem(),depth+1);err!=nil{return err}}
            end,err:=decoder.Token();if err!=nil{return err};if end!=json.Delim(']'){return errors.New("invalid request array")}
        case reflect.String:
            if _,ok:=token.(string);!ok{return errors.New("expected request string")}
        case reflect.Uint32,reflect.Uint64:
            number,ok:=token.(json.Number);if !ok{return errors.New("expected unsigned request integer")}
            if _,err=strconv.ParseUint(string(number),10,kind.Bits());err!=nil{return errors.New("invalid unsigned request integer")}
        default:
            return errors.New("unsupported request field type")
        }
        return nil
    }
    if err=value(reflect.TypeOf(req),0);err!=nil{return req,err}
    if _,err=decoder.Token();!errors.Is(err,io.EOF){return req,errors.New("trailing request data")}
    decoder=json.NewDecoder(bytes.NewReader(data));decoder.DisallowUnknownFields()
    if err=decoder.Decode(&req);err!=nil{return req,err}
    return req,nil
}

func validCapabilityHandle(raw uint64) bool {
    return raw!=0&&uint64(uintptr(raw))==raw&&windows.Handle(raw)!=windows.InvalidHandle
}

// ObjectBasicInformation exposes the access granted to the inherited handle;
// checking identity alone cannot distinguish a read-only receipt capability.
var queryCapabilityObject=windows.NewLazySystemDLL("ntdll.dll").NewProc("NtQueryObject")
func verifyRegularCapability(raw uint64, access uint32) error {
    if !validCapabilityHandle(raw){return errors.New("invalid file capability")}
    handle:=windows.Handle(raw)
    kind,err:=windows.GetFileType(handle);if err!=nil||kind!=windows.FILE_TYPE_DISK{return errors.New("capability is not a disk file")}
    var info windows.ByHandleFileInformation
    if err=windows.GetFileInformationByHandle(handle,&info);err!=nil{return err}
    if info.FileAttributes&(windows.FILE_ATTRIBUTE_DIRECTORY|windows.FILE_ATTRIBUTE_REPARSE_POINT)!=0{return errors.New("capability is not a plain file")}
    var basic [64]byte
    var returned uint32
    status,_,_:=queryCapabilityObject.Call(uintptr(handle),0,uintptr(unsafe.Pointer(&basic[0])),uintptr(len(basic)),uintptr(unsafe.Pointer(&returned)))
    if int32(status)<0{return errors.New("cannot query capability access")}
    granted:=*(*uint32)(unsafe.Pointer(&basic[4]))
    if granted&access!=access{return errors.New("capability lacks required file access")}
    return nil
}

func validateRequestCapabilities(req request) error {
    handles:=make(map[uint64]bool)
    for _,raw:=range []uint64{req.SourceHandle,req.ReceiptHandle,req.Root.Handle}{
        if !validCapabilityHandle(raw)||handles[raw]{return errors.New("invalid or repeated capability handle")};handles[raw]=true
    }
    for _,parent:=range req.Parents {
        if !validCapabilityHandle(parent.Handle)||handles[parent.Handle]{return errors.New("invalid or repeated parent handle")};handles[parent.Handle]=true
    }
    if req.Version!=1||req.OperationId==""||req.LayerId==""||req.SourceIdentity==""||req.ReceiptIdentity==""||req.SourceIdentity==req.ReceiptIdentity{return errors.New("invalid inherited request")}
    if err:=verifyRegularCapability(req.SourceHandle,windows.FILE_READ_DATA);err!=nil{return err}
    return verifyRegularCapability(req.ReceiptHandle,windows.FILE_WRITE_DATA)
}
