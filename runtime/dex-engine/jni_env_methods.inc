// Generated from the JNINativeInterface table of jni.h: the C++ methods of JNIEnv, as in
// the JNI specification's jni.h (each calls the table's entry with this env). Variadic calls
// forward their arguments to the table's variadic entries (JNI_ABI), with C promotions.
jint GetVersion() { return functions->GetVersion(this); }
jclass DefineClass(const char* a0, jobject a1, const jbyte* a2, jsize a3) { return functions->DefineClass(this, a0, a1, a2, a3); }
jclass FindClass(const char* a0) { return functions->FindClass(this, a0); }
jmethodID FromReflectedMethod(jobject a0) { return functions->FromReflectedMethod(this, a0); }
jfieldID FromReflectedField(jobject a0) { return functions->FromReflectedField(this, a0); }
jobject ToReflectedMethod(jclass a0, jmethodID a1, jboolean a2) { return functions->ToReflectedMethod(this, a0, a1, a2); }
jclass GetSuperclass(jclass a0) { return functions->GetSuperclass(this, a0); }
jboolean IsAssignableFrom(jclass a0, jclass a1) { return functions->IsAssignableFrom(this, a0, a1); }
jobject ToReflectedField(jclass a0, jfieldID a1, jboolean a2) { return functions->ToReflectedField(this, a0, a1, a2); }
jint Throw(jthrowable a0) { return functions->Throw(this, a0); }
jint ThrowNew(jclass a0, const char* a1) { return functions->ThrowNew(this, a0, a1); }
jthrowable ExceptionOccurred() { return functions->ExceptionOccurred(this); }
void ExceptionDescribe() { functions->ExceptionDescribe(this); }
void ExceptionClear() { functions->ExceptionClear(this); }
void FatalError(const char* a0) { functions->FatalError(this, a0); }
jint PushLocalFrame(jint a0) { return functions->PushLocalFrame(this, a0); }
jobject PopLocalFrame(jobject a0) { return functions->PopLocalFrame(this, a0); }
jobject NewGlobalRef(jobject a0) { return functions->NewGlobalRef(this, a0); }
void DeleteGlobalRef(jobject a0) { functions->DeleteGlobalRef(this, a0); }
void DeleteLocalRef(jobject a0) { functions->DeleteLocalRef(this, a0); }
jboolean IsSameObject(jobject a0, jobject a1) { return functions->IsSameObject(this, a0, a1); }
jobject NewLocalRef(jobject a0) { return functions->NewLocalRef(this, a0); }
jint EnsureLocalCapacity(jint a0) { return functions->EnsureLocalCapacity(this, a0); }
jobject AllocObject(jclass a0) { return functions->AllocObject(this, a0); }
template <typename... Args> jobject NewObject(jclass a0, jmethodID a1, Args... args) { return functions->NewObject(this, a0, a1, args...); }
jobject NewObjectV(jclass a0, jmethodID a1, jni_va_list a2) { return functions->NewObjectV(this, a0, a1, a2); }
jobject NewObjectA(jclass a0, jmethodID a1, const jvalue* a2) { return functions->NewObjectA(this, a0, a1, a2); }
jclass GetObjectClass(jobject a0) { return functions->GetObjectClass(this, a0); }
jboolean IsInstanceOf(jobject a0, jclass a1) { return functions->IsInstanceOf(this, a0, a1); }
jmethodID GetMethodID(jclass a0, const char* a1, const char* a2) { return functions->GetMethodID(this, a0, a1, a2); }
template <typename... Args> jobject CallObjectMethod(jobject a0, jmethodID a1, Args... args) { return functions->CallObjectMethod(this, a0, a1, args...); }
jobject CallObjectMethodV(jobject a0, jmethodID a1, jni_va_list a2) { return functions->CallObjectMethodV(this, a0, a1, a2); }
jobject CallObjectMethodA(jobject a0, jmethodID a1, const jvalue* a2) { return functions->CallObjectMethodA(this, a0, a1, a2); }
template <typename... Args> jboolean CallBooleanMethod(jobject a0, jmethodID a1, Args... args) { return functions->CallBooleanMethod(this, a0, a1, args...); }
jboolean CallBooleanMethodV(jobject a0, jmethodID a1, jni_va_list a2) { return functions->CallBooleanMethodV(this, a0, a1, a2); }
jboolean CallBooleanMethodA(jobject a0, jmethodID a1, const jvalue* a2) { return functions->CallBooleanMethodA(this, a0, a1, a2); }
template <typename... Args> jbyte CallByteMethod(jobject a0, jmethodID a1, Args... args) { return functions->CallByteMethod(this, a0, a1, args...); }
jbyte CallByteMethodV(jobject a0, jmethodID a1, jni_va_list a2) { return functions->CallByteMethodV(this, a0, a1, a2); }
jbyte CallByteMethodA(jobject a0, jmethodID a1, const jvalue* a2) { return functions->CallByteMethodA(this, a0, a1, a2); }
template <typename... Args> jchar CallCharMethod(jobject a0, jmethodID a1, Args... args) { return functions->CallCharMethod(this, a0, a1, args...); }
jchar CallCharMethodV(jobject a0, jmethodID a1, jni_va_list a2) { return functions->CallCharMethodV(this, a0, a1, a2); }
jchar CallCharMethodA(jobject a0, jmethodID a1, const jvalue* a2) { return functions->CallCharMethodA(this, a0, a1, a2); }
template <typename... Args> jshort CallShortMethod(jobject a0, jmethodID a1, Args... args) { return functions->CallShortMethod(this, a0, a1, args...); }
jshort CallShortMethodV(jobject a0, jmethodID a1, jni_va_list a2) { return functions->CallShortMethodV(this, a0, a1, a2); }
jshort CallShortMethodA(jobject a0, jmethodID a1, const jvalue* a2) { return functions->CallShortMethodA(this, a0, a1, a2); }
template <typename... Args> jint CallIntMethod(jobject a0, jmethodID a1, Args... args) { return functions->CallIntMethod(this, a0, a1, args...); }
jint CallIntMethodV(jobject a0, jmethodID a1, jni_va_list a2) { return functions->CallIntMethodV(this, a0, a1, a2); }
jint CallIntMethodA(jobject a0, jmethodID a1, const jvalue* a2) { return functions->CallIntMethodA(this, a0, a1, a2); }
template <typename... Args> jlong CallLongMethod(jobject a0, jmethodID a1, Args... args) { return functions->CallLongMethod(this, a0, a1, args...); }
jlong CallLongMethodV(jobject a0, jmethodID a1, jni_va_list a2) { return functions->CallLongMethodV(this, a0, a1, a2); }
jlong CallLongMethodA(jobject a0, jmethodID a1, const jvalue* a2) { return functions->CallLongMethodA(this, a0, a1, a2); }
template <typename... Args> jfloat CallFloatMethod(jobject a0, jmethodID a1, Args... args) { return functions->CallFloatMethod(this, a0, a1, args...); }
jfloat CallFloatMethodV(jobject a0, jmethodID a1, jni_va_list a2) { return functions->CallFloatMethodV(this, a0, a1, a2); }
jfloat CallFloatMethodA(jobject a0, jmethodID a1, const jvalue* a2) { return functions->CallFloatMethodA(this, a0, a1, a2); }
template <typename... Args> jdouble CallDoubleMethod(jobject a0, jmethodID a1, Args... args) { return functions->CallDoubleMethod(this, a0, a1, args...); }
jdouble CallDoubleMethodV(jobject a0, jmethodID a1, jni_va_list a2) { return functions->CallDoubleMethodV(this, a0, a1, a2); }
jdouble CallDoubleMethodA(jobject a0, jmethodID a1, const jvalue* a2) { return functions->CallDoubleMethodA(this, a0, a1, a2); }
template <typename... Args> void CallVoidMethod(jobject a0, jmethodID a1, Args... args) { functions->CallVoidMethod(this, a0, a1, args...); }
void CallVoidMethodV(jobject a0, jmethodID a1, jni_va_list a2) { functions->CallVoidMethodV(this, a0, a1, a2); }
void CallVoidMethodA(jobject a0, jmethodID a1, const jvalue* a2) { functions->CallVoidMethodA(this, a0, a1, a2); }
template <typename... Args> jobject CallNonvirtualObjectMethod(jobject a0, jclass a1, jmethodID a2, Args... args) { return functions->CallNonvirtualObjectMethod(this, a0, a1, a2, args...); }
jobject CallNonvirtualObjectMethodV(jobject a0, jclass a1, jmethodID a2, jni_va_list a3) { return functions->CallNonvirtualObjectMethodV(this, a0, a1, a2, a3); }
jobject CallNonvirtualObjectMethodA(jobject a0, jclass a1, jmethodID a2, const jvalue* a3) { return functions->CallNonvirtualObjectMethodA(this, a0, a1, a2, a3); }
template <typename... Args> jboolean CallNonvirtualBooleanMethod(jobject a0, jclass a1, jmethodID a2, Args... args) { return functions->CallNonvirtualBooleanMethod(this, a0, a1, a2, args...); }
jboolean CallNonvirtualBooleanMethodV(jobject a0, jclass a1, jmethodID a2, jni_va_list a3) { return functions->CallNonvirtualBooleanMethodV(this, a0, a1, a2, a3); }
jboolean CallNonvirtualBooleanMethodA(jobject a0, jclass a1, jmethodID a2, const jvalue* a3) { return functions->CallNonvirtualBooleanMethodA(this, a0, a1, a2, a3); }
template <typename... Args> jbyte CallNonvirtualByteMethod(jobject a0, jclass a1, jmethodID a2, Args... args) { return functions->CallNonvirtualByteMethod(this, a0, a1, a2, args...); }
jbyte CallNonvirtualByteMethodV(jobject a0, jclass a1, jmethodID a2, jni_va_list a3) { return functions->CallNonvirtualByteMethodV(this, a0, a1, a2, a3); }
jbyte CallNonvirtualByteMethodA(jobject a0, jclass a1, jmethodID a2, const jvalue* a3) { return functions->CallNonvirtualByteMethodA(this, a0, a1, a2, a3); }
template <typename... Args> jchar CallNonvirtualCharMethod(jobject a0, jclass a1, jmethodID a2, Args... args) { return functions->CallNonvirtualCharMethod(this, a0, a1, a2, args...); }
jchar CallNonvirtualCharMethodV(jobject a0, jclass a1, jmethodID a2, jni_va_list a3) { return functions->CallNonvirtualCharMethodV(this, a0, a1, a2, a3); }
jchar CallNonvirtualCharMethodA(jobject a0, jclass a1, jmethodID a2, const jvalue* a3) { return functions->CallNonvirtualCharMethodA(this, a0, a1, a2, a3); }
template <typename... Args> jshort CallNonvirtualShortMethod(jobject a0, jclass a1, jmethodID a2, Args... args) { return functions->CallNonvirtualShortMethod(this, a0, a1, a2, args...); }
jshort CallNonvirtualShortMethodV(jobject a0, jclass a1, jmethodID a2, jni_va_list a3) { return functions->CallNonvirtualShortMethodV(this, a0, a1, a2, a3); }
jshort CallNonvirtualShortMethodA(jobject a0, jclass a1, jmethodID a2, const jvalue* a3) { return functions->CallNonvirtualShortMethodA(this, a0, a1, a2, a3); }
template <typename... Args> jint CallNonvirtualIntMethod(jobject a0, jclass a1, jmethodID a2, Args... args) { return functions->CallNonvirtualIntMethod(this, a0, a1, a2, args...); }
jint CallNonvirtualIntMethodV(jobject a0, jclass a1, jmethodID a2, jni_va_list a3) { return functions->CallNonvirtualIntMethodV(this, a0, a1, a2, a3); }
jint CallNonvirtualIntMethodA(jobject a0, jclass a1, jmethodID a2, const jvalue* a3) { return functions->CallNonvirtualIntMethodA(this, a0, a1, a2, a3); }
template <typename... Args> jlong CallNonvirtualLongMethod(jobject a0, jclass a1, jmethodID a2, Args... args) { return functions->CallNonvirtualLongMethod(this, a0, a1, a2, args...); }
jlong CallNonvirtualLongMethodV(jobject a0, jclass a1, jmethodID a2, jni_va_list a3) { return functions->CallNonvirtualLongMethodV(this, a0, a1, a2, a3); }
jlong CallNonvirtualLongMethodA(jobject a0, jclass a1, jmethodID a2, const jvalue* a3) { return functions->CallNonvirtualLongMethodA(this, a0, a1, a2, a3); }
template <typename... Args> jfloat CallNonvirtualFloatMethod(jobject a0, jclass a1, jmethodID a2, Args... args) { return functions->CallNonvirtualFloatMethod(this, a0, a1, a2, args...); }
jfloat CallNonvirtualFloatMethodV(jobject a0, jclass a1, jmethodID a2, jni_va_list a3) { return functions->CallNonvirtualFloatMethodV(this, a0, a1, a2, a3); }
jfloat CallNonvirtualFloatMethodA(jobject a0, jclass a1, jmethodID a2, const jvalue* a3) { return functions->CallNonvirtualFloatMethodA(this, a0, a1, a2, a3); }
template <typename... Args> jdouble CallNonvirtualDoubleMethod(jobject a0, jclass a1, jmethodID a2, Args... args) { return functions->CallNonvirtualDoubleMethod(this, a0, a1, a2, args...); }
jdouble CallNonvirtualDoubleMethodV(jobject a0, jclass a1, jmethodID a2, jni_va_list a3) { return functions->CallNonvirtualDoubleMethodV(this, a0, a1, a2, a3); }
jdouble CallNonvirtualDoubleMethodA(jobject a0, jclass a1, jmethodID a2, const jvalue* a3) { return functions->CallNonvirtualDoubleMethodA(this, a0, a1, a2, a3); }
template <typename... Args> void CallNonvirtualVoidMethod(jobject a0, jclass a1, jmethodID a2, Args... args) { functions->CallNonvirtualVoidMethod(this, a0, a1, a2, args...); }
void CallNonvirtualVoidMethodV(jobject a0, jclass a1, jmethodID a2, jni_va_list a3) { functions->CallNonvirtualVoidMethodV(this, a0, a1, a2, a3); }
void CallNonvirtualVoidMethodA(jobject a0, jclass a1, jmethodID a2, const jvalue* a3) { functions->CallNonvirtualVoidMethodA(this, a0, a1, a2, a3); }
jfieldID GetFieldID(jclass a0, const char* a1, const char* a2) { return functions->GetFieldID(this, a0, a1, a2); }
jobject GetObjectField(jobject a0, jfieldID a1) { return functions->GetObjectField(this, a0, a1); }
jboolean GetBooleanField(jobject a0, jfieldID a1) { return functions->GetBooleanField(this, a0, a1); }
jbyte GetByteField(jobject a0, jfieldID a1) { return functions->GetByteField(this, a0, a1); }
jchar GetCharField(jobject a0, jfieldID a1) { return functions->GetCharField(this, a0, a1); }
jshort GetShortField(jobject a0, jfieldID a1) { return functions->GetShortField(this, a0, a1); }
jint GetIntField(jobject a0, jfieldID a1) { return functions->GetIntField(this, a0, a1); }
jlong GetLongField(jobject a0, jfieldID a1) { return functions->GetLongField(this, a0, a1); }
jfloat GetFloatField(jobject a0, jfieldID a1) { return functions->GetFloatField(this, a0, a1); }
jdouble GetDoubleField(jobject a0, jfieldID a1) { return functions->GetDoubleField(this, a0, a1); }
void SetObjectField(jobject a0, jfieldID a1, jobject a2) { functions->SetObjectField(this, a0, a1, a2); }
void SetBooleanField(jobject a0, jfieldID a1, jboolean a2) { functions->SetBooleanField(this, a0, a1, a2); }
void SetByteField(jobject a0, jfieldID a1, jbyte a2) { functions->SetByteField(this, a0, a1, a2); }
void SetCharField(jobject a0, jfieldID a1, jchar a2) { functions->SetCharField(this, a0, a1, a2); }
void SetShortField(jobject a0, jfieldID a1, jshort a2) { functions->SetShortField(this, a0, a1, a2); }
void SetIntField(jobject a0, jfieldID a1, jint a2) { functions->SetIntField(this, a0, a1, a2); }
void SetLongField(jobject a0, jfieldID a1, jlong a2) { functions->SetLongField(this, a0, a1, a2); }
void SetFloatField(jobject a0, jfieldID a1, jfloat a2) { functions->SetFloatField(this, a0, a1, a2); }
void SetDoubleField(jobject a0, jfieldID a1, jdouble a2) { functions->SetDoubleField(this, a0, a1, a2); }
jmethodID GetStaticMethodID(jclass a0, const char* a1, const char* a2) { return functions->GetStaticMethodID(this, a0, a1, a2); }
template <typename... Args> jobject CallStaticObjectMethod(jclass a0, jmethodID a1, Args... args) { return functions->CallStaticObjectMethod(this, a0, a1, args...); }
jobject CallStaticObjectMethodV(jclass a0, jmethodID a1, jni_va_list a2) { return functions->CallStaticObjectMethodV(this, a0, a1, a2); }
jobject CallStaticObjectMethodA(jclass a0, jmethodID a1, const jvalue* a2) { return functions->CallStaticObjectMethodA(this, a0, a1, a2); }
template <typename... Args> jboolean CallStaticBooleanMethod(jclass a0, jmethodID a1, Args... args) { return functions->CallStaticBooleanMethod(this, a0, a1, args...); }
jboolean CallStaticBooleanMethodV(jclass a0, jmethodID a1, jni_va_list a2) { return functions->CallStaticBooleanMethodV(this, a0, a1, a2); }
jboolean CallStaticBooleanMethodA(jclass a0, jmethodID a1, const jvalue* a2) { return functions->CallStaticBooleanMethodA(this, a0, a1, a2); }
template <typename... Args> jbyte CallStaticByteMethod(jclass a0, jmethodID a1, Args... args) { return functions->CallStaticByteMethod(this, a0, a1, args...); }
jbyte CallStaticByteMethodV(jclass a0, jmethodID a1, jni_va_list a2) { return functions->CallStaticByteMethodV(this, a0, a1, a2); }
jbyte CallStaticByteMethodA(jclass a0, jmethodID a1, const jvalue* a2) { return functions->CallStaticByteMethodA(this, a0, a1, a2); }
template <typename... Args> jchar CallStaticCharMethod(jclass a0, jmethodID a1, Args... args) { return functions->CallStaticCharMethod(this, a0, a1, args...); }
jchar CallStaticCharMethodV(jclass a0, jmethodID a1, jni_va_list a2) { return functions->CallStaticCharMethodV(this, a0, a1, a2); }
jchar CallStaticCharMethodA(jclass a0, jmethodID a1, const jvalue* a2) { return functions->CallStaticCharMethodA(this, a0, a1, a2); }
template <typename... Args> jshort CallStaticShortMethod(jclass a0, jmethodID a1, Args... args) { return functions->CallStaticShortMethod(this, a0, a1, args...); }
jshort CallStaticShortMethodV(jclass a0, jmethodID a1, jni_va_list a2) { return functions->CallStaticShortMethodV(this, a0, a1, a2); }
jshort CallStaticShortMethodA(jclass a0, jmethodID a1, const jvalue* a2) { return functions->CallStaticShortMethodA(this, a0, a1, a2); }
template <typename... Args> jint CallStaticIntMethod(jclass a0, jmethodID a1, Args... args) { return functions->CallStaticIntMethod(this, a0, a1, args...); }
jint CallStaticIntMethodV(jclass a0, jmethodID a1, jni_va_list a2) { return functions->CallStaticIntMethodV(this, a0, a1, a2); }
jint CallStaticIntMethodA(jclass a0, jmethodID a1, const jvalue* a2) { return functions->CallStaticIntMethodA(this, a0, a1, a2); }
template <typename... Args> jlong CallStaticLongMethod(jclass a0, jmethodID a1, Args... args) { return functions->CallStaticLongMethod(this, a0, a1, args...); }
jlong CallStaticLongMethodV(jclass a0, jmethodID a1, jni_va_list a2) { return functions->CallStaticLongMethodV(this, a0, a1, a2); }
jlong CallStaticLongMethodA(jclass a0, jmethodID a1, const jvalue* a2) { return functions->CallStaticLongMethodA(this, a0, a1, a2); }
template <typename... Args> jfloat CallStaticFloatMethod(jclass a0, jmethodID a1, Args... args) { return functions->CallStaticFloatMethod(this, a0, a1, args...); }
jfloat CallStaticFloatMethodV(jclass a0, jmethodID a1, jni_va_list a2) { return functions->CallStaticFloatMethodV(this, a0, a1, a2); }
jfloat CallStaticFloatMethodA(jclass a0, jmethodID a1, const jvalue* a2) { return functions->CallStaticFloatMethodA(this, a0, a1, a2); }
template <typename... Args> jdouble CallStaticDoubleMethod(jclass a0, jmethodID a1, Args... args) { return functions->CallStaticDoubleMethod(this, a0, a1, args...); }
jdouble CallStaticDoubleMethodV(jclass a0, jmethodID a1, jni_va_list a2) { return functions->CallStaticDoubleMethodV(this, a0, a1, a2); }
jdouble CallStaticDoubleMethodA(jclass a0, jmethodID a1, const jvalue* a2) { return functions->CallStaticDoubleMethodA(this, a0, a1, a2); }
template <typename... Args> void CallStaticVoidMethod(jclass a0, jmethodID a1, Args... args) { functions->CallStaticVoidMethod(this, a0, a1, args...); }
void CallStaticVoidMethodV(jclass a0, jmethodID a1, jni_va_list a2) { functions->CallStaticVoidMethodV(this, a0, a1, a2); }
void CallStaticVoidMethodA(jclass a0, jmethodID a1, const jvalue* a2) { functions->CallStaticVoidMethodA(this, a0, a1, a2); }
jfieldID GetStaticFieldID(jclass a0, const char* a1, const char* a2) { return functions->GetStaticFieldID(this, a0, a1, a2); }
jobject GetStaticObjectField(jclass a0, jfieldID a1) { return functions->GetStaticObjectField(this, a0, a1); }
jboolean GetStaticBooleanField(jclass a0, jfieldID a1) { return functions->GetStaticBooleanField(this, a0, a1); }
jbyte GetStaticByteField(jclass a0, jfieldID a1) { return functions->GetStaticByteField(this, a0, a1); }
jchar GetStaticCharField(jclass a0, jfieldID a1) { return functions->GetStaticCharField(this, a0, a1); }
jshort GetStaticShortField(jclass a0, jfieldID a1) { return functions->GetStaticShortField(this, a0, a1); }
jint GetStaticIntField(jclass a0, jfieldID a1) { return functions->GetStaticIntField(this, a0, a1); }
jlong GetStaticLongField(jclass a0, jfieldID a1) { return functions->GetStaticLongField(this, a0, a1); }
jfloat GetStaticFloatField(jclass a0, jfieldID a1) { return functions->GetStaticFloatField(this, a0, a1); }
jdouble GetStaticDoubleField(jclass a0, jfieldID a1) { return functions->GetStaticDoubleField(this, a0, a1); }
void SetStaticObjectField(jclass a0, jfieldID a1, jobject a2) { functions->SetStaticObjectField(this, a0, a1, a2); }
void SetStaticBooleanField(jclass a0, jfieldID a1, jboolean a2) { functions->SetStaticBooleanField(this, a0, a1, a2); }
void SetStaticByteField(jclass a0, jfieldID a1, jbyte a2) { functions->SetStaticByteField(this, a0, a1, a2); }
void SetStaticCharField(jclass a0, jfieldID a1, jchar a2) { functions->SetStaticCharField(this, a0, a1, a2); }
void SetStaticShortField(jclass a0, jfieldID a1, jshort a2) { functions->SetStaticShortField(this, a0, a1, a2); }
void SetStaticIntField(jclass a0, jfieldID a1, jint a2) { functions->SetStaticIntField(this, a0, a1, a2); }
void SetStaticLongField(jclass a0, jfieldID a1, jlong a2) { functions->SetStaticLongField(this, a0, a1, a2); }
void SetStaticFloatField(jclass a0, jfieldID a1, jfloat a2) { functions->SetStaticFloatField(this, a0, a1, a2); }
void SetStaticDoubleField(jclass a0, jfieldID a1, jdouble a2) { functions->SetStaticDoubleField(this, a0, a1, a2); }
jstring NewString(const jchar* a0, jsize a1) { return functions->NewString(this, a0, a1); }
jsize GetStringLength(jstring a0) { return functions->GetStringLength(this, a0); }
const jchar* GetStringChars(jstring a0, jboolean* a1) { return functions->GetStringChars(this, a0, a1); }
void ReleaseStringChars(jstring a0, const jchar* a1) { functions->ReleaseStringChars(this, a0, a1); }
jstring NewStringUTF(const char* a0) { return functions->NewStringUTF(this, a0); }
jsize GetStringUTFLength(jstring a0) { return functions->GetStringUTFLength(this, a0); }
const char* GetStringUTFChars(jstring a0, jboolean* a1) { return functions->GetStringUTFChars(this, a0, a1); }
void ReleaseStringUTFChars(jstring a0, const char* a1) { functions->ReleaseStringUTFChars(this, a0, a1); }
jsize GetArrayLength(jarray a0) { return functions->GetArrayLength(this, a0); }
jobjectArray NewObjectArray(jsize a0, jclass a1, jobject a2) { return functions->NewObjectArray(this, a0, a1, a2); }
jobject GetObjectArrayElement(jobjectArray a0, jsize a1) { return functions->GetObjectArrayElement(this, a0, a1); }
void SetObjectArrayElement(jobjectArray a0, jsize a1, jobject a2) { functions->SetObjectArrayElement(this, a0, a1, a2); }
jbooleanArray NewBooleanArray(jsize a0) { return functions->NewBooleanArray(this, a0); }
jbyteArray NewByteArray(jsize a0) { return functions->NewByteArray(this, a0); }
jcharArray NewCharArray(jsize a0) { return functions->NewCharArray(this, a0); }
jshortArray NewShortArray(jsize a0) { return functions->NewShortArray(this, a0); }
jintArray NewIntArray(jsize a0) { return functions->NewIntArray(this, a0); }
jlongArray NewLongArray(jsize a0) { return functions->NewLongArray(this, a0); }
jfloatArray NewFloatArray(jsize a0) { return functions->NewFloatArray(this, a0); }
jdoubleArray NewDoubleArray(jsize a0) { return functions->NewDoubleArray(this, a0); }
jboolean* GetBooleanArrayElements(jbooleanArray a0, jboolean* a1) { return functions->GetBooleanArrayElements(this, a0, a1); }
jbyte* GetByteArrayElements(jbyteArray a0, jboolean* a1) { return functions->GetByteArrayElements(this, a0, a1); }
jchar* GetCharArrayElements(jcharArray a0, jboolean* a1) { return functions->GetCharArrayElements(this, a0, a1); }
jshort* GetShortArrayElements(jshortArray a0, jboolean* a1) { return functions->GetShortArrayElements(this, a0, a1); }
jint* GetIntArrayElements(jintArray a0, jboolean* a1) { return functions->GetIntArrayElements(this, a0, a1); }
jlong* GetLongArrayElements(jlongArray a0, jboolean* a1) { return functions->GetLongArrayElements(this, a0, a1); }
jfloat* GetFloatArrayElements(jfloatArray a0, jboolean* a1) { return functions->GetFloatArrayElements(this, a0, a1); }
jdouble* GetDoubleArrayElements(jdoubleArray a0, jboolean* a1) { return functions->GetDoubleArrayElements(this, a0, a1); }
void ReleaseBooleanArrayElements(jbooleanArray a0, jboolean* a1, jint a2) { functions->ReleaseBooleanArrayElements(this, a0, a1, a2); }
void ReleaseByteArrayElements(jbyteArray a0, jbyte* a1, jint a2) { functions->ReleaseByteArrayElements(this, a0, a1, a2); }
void ReleaseCharArrayElements(jcharArray a0, jchar* a1, jint a2) { functions->ReleaseCharArrayElements(this, a0, a1, a2); }
void ReleaseShortArrayElements(jshortArray a0, jshort* a1, jint a2) { functions->ReleaseShortArrayElements(this, a0, a1, a2); }
void ReleaseIntArrayElements(jintArray a0, jint* a1, jint a2) { functions->ReleaseIntArrayElements(this, a0, a1, a2); }
void ReleaseLongArrayElements(jlongArray a0, jlong* a1, jint a2) { functions->ReleaseLongArrayElements(this, a0, a1, a2); }
void ReleaseFloatArrayElements(jfloatArray a0, jfloat* a1, jint a2) { functions->ReleaseFloatArrayElements(this, a0, a1, a2); }
void ReleaseDoubleArrayElements(jdoubleArray a0, jdouble* a1, jint a2) { functions->ReleaseDoubleArrayElements(this, a0, a1, a2); }
void GetBooleanArrayRegion(jbooleanArray a0, jsize a1, jsize a2, jboolean* a3) { functions->GetBooleanArrayRegion(this, a0, a1, a2, a3); }
void GetByteArrayRegion(jbyteArray a0, jsize a1, jsize a2, jbyte* a3) { functions->GetByteArrayRegion(this, a0, a1, a2, a3); }
void GetCharArrayRegion(jcharArray a0, jsize a1, jsize a2, jchar* a3) { functions->GetCharArrayRegion(this, a0, a1, a2, a3); }
void GetShortArrayRegion(jshortArray a0, jsize a1, jsize a2, jshort* a3) { functions->GetShortArrayRegion(this, a0, a1, a2, a3); }
void GetIntArrayRegion(jintArray a0, jsize a1, jsize a2, jint* a3) { functions->GetIntArrayRegion(this, a0, a1, a2, a3); }
void GetLongArrayRegion(jlongArray a0, jsize a1, jsize a2, jlong* a3) { functions->GetLongArrayRegion(this, a0, a1, a2, a3); }
void GetFloatArrayRegion(jfloatArray a0, jsize a1, jsize a2, jfloat* a3) { functions->GetFloatArrayRegion(this, a0, a1, a2, a3); }
void GetDoubleArrayRegion(jdoubleArray a0, jsize a1, jsize a2, jdouble* a3) { functions->GetDoubleArrayRegion(this, a0, a1, a2, a3); }
void SetBooleanArrayRegion(jbooleanArray a0, jsize a1, jsize a2, const jboolean* a3) { functions->SetBooleanArrayRegion(this, a0, a1, a2, a3); }
void SetByteArrayRegion(jbyteArray a0, jsize a1, jsize a2, const jbyte* a3) { functions->SetByteArrayRegion(this, a0, a1, a2, a3); }
void SetCharArrayRegion(jcharArray a0, jsize a1, jsize a2, const jchar* a3) { functions->SetCharArrayRegion(this, a0, a1, a2, a3); }
void SetShortArrayRegion(jshortArray a0, jsize a1, jsize a2, const jshort* a3) { functions->SetShortArrayRegion(this, a0, a1, a2, a3); }
void SetIntArrayRegion(jintArray a0, jsize a1, jsize a2, const jint* a3) { functions->SetIntArrayRegion(this, a0, a1, a2, a3); }
void SetLongArrayRegion(jlongArray a0, jsize a1, jsize a2, const jlong* a3) { functions->SetLongArrayRegion(this, a0, a1, a2, a3); }
void SetFloatArrayRegion(jfloatArray a0, jsize a1, jsize a2, const jfloat* a3) { functions->SetFloatArrayRegion(this, a0, a1, a2, a3); }
void SetDoubleArrayRegion(jdoubleArray a0, jsize a1, jsize a2, const jdouble* a3) { functions->SetDoubleArrayRegion(this, a0, a1, a2, a3); }
jint RegisterNatives(jclass a0, const JNINativeMethod* a1, jint a2) { return functions->RegisterNatives(this, a0, a1, a2); }
jint UnregisterNatives(jclass a0) { return functions->UnregisterNatives(this, a0); }
jint MonitorEnter(jobject a0) { return functions->MonitorEnter(this, a0); }
jint MonitorExit(jobject a0) { return functions->MonitorExit(this, a0); }
jint GetJavaVM(JavaVM** a0) { return functions->GetJavaVM(this, a0); }
void GetStringRegion(jstring a0, jsize a1, jsize a2, jchar* a3) { functions->GetStringRegion(this, a0, a1, a2, a3); }
void GetStringUTFRegion(jstring a0, jsize a1, jsize a2, char* a3) { functions->GetStringUTFRegion(this, a0, a1, a2, a3); }
void* GetPrimitiveArrayCritical(jarray a0, jboolean* a1) { return functions->GetPrimitiveArrayCritical(this, a0, a1); }
void ReleasePrimitiveArrayCritical(jarray a0, void* a1, jint a2) { functions->ReleasePrimitiveArrayCritical(this, a0, a1, a2); }
const jchar* GetStringCritical(jstring a0, jboolean* a1) { return functions->GetStringCritical(this, a0, a1); }
void ReleaseStringCritical(jstring a0, const jchar* a1) { functions->ReleaseStringCritical(this, a0, a1); }
jweak NewWeakGlobalRef(jobject a0) { return functions->NewWeakGlobalRef(this, a0); }
void DeleteWeakGlobalRef(jweak a0) { functions->DeleteWeakGlobalRef(this, a0); }
jboolean ExceptionCheck() { return functions->ExceptionCheck(this); }
jobject NewDirectByteBuffer(void* a0, jlong a1) { return functions->NewDirectByteBuffer(this, a0, a1); }
void* GetDirectBufferAddress(jobject a0) { return functions->GetDirectBufferAddress(this, a0); }
jlong GetDirectBufferCapacity(jobject a0) { return functions->GetDirectBufferCapacity(this, a0); }
jobjectRefType GetObjectRefType(jobject a0) { return functions->GetObjectRefType(this, a0); }
